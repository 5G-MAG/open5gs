
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "amf_event_notification.h"

OpenAPI_amf_event_notification_t *OpenAPI_amf_event_notification_create(
    char *notify_correlation_id,
    char *subs_change_notify_correlation_id,
    OpenAPI_list_t *report_list,
    OpenAPI_amf_event_subs_sync_info_t *event_subs_sync_info,
    char *amf_id
)
{
    OpenAPI_amf_event_notification_t *amf_event_notification_local_var = ogs_malloc(sizeof(OpenAPI_amf_event_notification_t));
    ogs_assert(amf_event_notification_local_var);

    amf_event_notification_local_var->notify_correlation_id = notify_correlation_id;
    amf_event_notification_local_var->subs_change_notify_correlation_id = subs_change_notify_correlation_id;
    amf_event_notification_local_var->report_list = report_list;
    amf_event_notification_local_var->event_subs_sync_info = event_subs_sync_info;
    amf_event_notification_local_var->amf_id = amf_id;

    return amf_event_notification_local_var;
}

void OpenAPI_amf_event_notification_free(OpenAPI_amf_event_notification_t *amf_event_notification)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == amf_event_notification) {
        return;
    }
    if (amf_event_notification->notify_correlation_id) {
        ogs_free(amf_event_notification->notify_correlation_id);
        amf_event_notification->notify_correlation_id = NULL;
    }
    if (amf_event_notification->subs_change_notify_correlation_id) {
        ogs_free(amf_event_notification->subs_change_notify_correlation_id);
        amf_event_notification->subs_change_notify_correlation_id = NULL;
    }
    if (amf_event_notification->report_list) {
        OpenAPI_list_for_each(amf_event_notification->report_list, node) {
            OpenAPI_amf_event_report_free(node->data);
        }
        OpenAPI_list_free(amf_event_notification->report_list);
        amf_event_notification->report_list = NULL;
    }
    if (amf_event_notification->event_subs_sync_info) {
        OpenAPI_amf_event_subs_sync_info_free(amf_event_notification->event_subs_sync_info);
        amf_event_notification->event_subs_sync_info = NULL;
    }
    if (amf_event_notification->amf_id) {
        ogs_free(amf_event_notification->amf_id);
        amf_event_notification->amf_id = NULL;
    }
    ogs_free(amf_event_notification);
}

cJSON *OpenAPI_amf_event_notification_convertToJSON(OpenAPI_amf_event_notification_t *amf_event_notification)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (amf_event_notification == NULL) {
        ogs_error("OpenAPI_amf_event_notification_convertToJSON() failed [AmfEventNotification]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (amf_event_notification->notify_correlation_id) {
    if (cJSON_AddStringToObject(item, "notifyCorrelationId", amf_event_notification->notify_correlation_id) == NULL) {
        ogs_error("OpenAPI_amf_event_notification_convertToJSON() failed [notify_correlation_id]");
        goto end;
    }
    }

    if (amf_event_notification->subs_change_notify_correlation_id) {
    if (cJSON_AddStringToObject(item, "subsChangeNotifyCorrelationId", amf_event_notification->subs_change_notify_correlation_id) == NULL) {
        ogs_error("OpenAPI_amf_event_notification_convertToJSON() failed [subs_change_notify_correlation_id]");
        goto end;
    }
    }

    if (amf_event_notification->report_list) {
    cJSON *report_listList = cJSON_AddArrayToObject(item, "reportList");
    if (report_listList == NULL) {
        ogs_error("OpenAPI_amf_event_notification_convertToJSON() failed [report_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_notification->report_list, node) {
        cJSON *itemLocal = OpenAPI_amf_event_report_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_notification_convertToJSON() failed [report_list]");
            goto end;
        }
        cJSON_AddItemToArray(report_listList, itemLocal);
    }
    }

    if (amf_event_notification->event_subs_sync_info) {
    cJSON *event_subs_sync_info_local_JSON = OpenAPI_amf_event_subs_sync_info_convertToJSON(amf_event_notification->event_subs_sync_info);
    if (event_subs_sync_info_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_event_notification_convertToJSON() failed [event_subs_sync_info]");
        goto end;
    }
    cJSON_AddItemToObject(item, "eventSubsSyncInfo", event_subs_sync_info_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_event_notification_convertToJSON() failed [event_subs_sync_info]");
        goto end;
    }
    }

    if (amf_event_notification->amf_id) {
    if (cJSON_AddStringToObject(item, "amfId", amf_event_notification->amf_id) == NULL) {
        ogs_error("OpenAPI_amf_event_notification_convertToJSON() failed [amf_id]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_amf_event_notification_t *OpenAPI_amf_event_notification_parseFromJSON(cJSON *amf_event_notificationJSON)
{
    OpenAPI_amf_event_notification_t *amf_event_notification_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *notify_correlation_id = NULL;
    cJSON *subs_change_notify_correlation_id = NULL;
    cJSON *report_list = NULL;
    OpenAPI_list_t *report_listList = NULL;
    cJSON *event_subs_sync_info = NULL;
    OpenAPI_amf_event_subs_sync_info_t *event_subs_sync_info_local_nonprim = NULL;
    cJSON *amf_id = NULL;
    notify_correlation_id = cJSON_GetObjectItemCaseSensitive(amf_event_notificationJSON, "notifyCorrelationId");
    if (notify_correlation_id) {
    if (!cJSON_IsString(notify_correlation_id) && !cJSON_IsNull(notify_correlation_id)) {
        ogs_error("OpenAPI_amf_event_notification_parseFromJSON() failed [notify_correlation_id]");
        goto end;
    }
    }

    subs_change_notify_correlation_id = cJSON_GetObjectItemCaseSensitive(amf_event_notificationJSON, "subsChangeNotifyCorrelationId");
    if (subs_change_notify_correlation_id) {
    if (!cJSON_IsString(subs_change_notify_correlation_id) && !cJSON_IsNull(subs_change_notify_correlation_id)) {
        ogs_error("OpenAPI_amf_event_notification_parseFromJSON() failed [subs_change_notify_correlation_id]");
        goto end;
    }
    }

    report_list = cJSON_GetObjectItemCaseSensitive(amf_event_notificationJSON, "reportList");
    if (report_list) {
        cJSON *report_list_local = NULL;
        if (!cJSON_IsArray(report_list)) {
            ogs_error("OpenAPI_amf_event_notification_parseFromJSON() failed [report_list]");
            goto end;
        }

        report_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(report_list_local, report_list) {
            if (!cJSON_IsObject(report_list_local)) {
                ogs_error("OpenAPI_amf_event_notification_parseFromJSON() failed [report_list]");
                goto end;
            }
            OpenAPI_amf_event_report_t *report_listItem = OpenAPI_amf_event_report_parseFromJSON(report_list_local);
            if (!report_listItem) {
                ogs_error("No report_listItem");
                goto end;
            }
            OpenAPI_list_add(report_listList, report_listItem);
        }
    }

    event_subs_sync_info = cJSON_GetObjectItemCaseSensitive(amf_event_notificationJSON, "eventSubsSyncInfo");
    if (event_subs_sync_info) {
    event_subs_sync_info_local_nonprim = OpenAPI_amf_event_subs_sync_info_parseFromJSON(event_subs_sync_info);
    if (!event_subs_sync_info_local_nonprim) {
        ogs_error("OpenAPI_amf_event_subs_sync_info_parseFromJSON failed [event_subs_sync_info]");
        goto end;
    }
    }

    amf_id = cJSON_GetObjectItemCaseSensitive(amf_event_notificationJSON, "amfId");
    if (amf_id) {
    if (!cJSON_IsString(amf_id) && !cJSON_IsNull(amf_id)) {
        ogs_error("OpenAPI_amf_event_notification_parseFromJSON() failed [amf_id]");
        goto end;
    }
    }

    amf_event_notification_local_var = OpenAPI_amf_event_notification_create (
        notify_correlation_id && !cJSON_IsNull(notify_correlation_id) ? ogs_strdup(notify_correlation_id->valuestring) : NULL,
        subs_change_notify_correlation_id && !cJSON_IsNull(subs_change_notify_correlation_id) ? ogs_strdup(subs_change_notify_correlation_id->valuestring) : NULL,
        report_list ? report_listList : NULL,
        event_subs_sync_info ? event_subs_sync_info_local_nonprim : NULL,
        amf_id && !cJSON_IsNull(amf_id) ? ogs_strdup(amf_id->valuestring) : NULL
    );

    return amf_event_notification_local_var;
end:
    if (report_listList) {
        OpenAPI_list_for_each(report_listList, node) {
            OpenAPI_amf_event_report_free(node->data);
        }
        OpenAPI_list_free(report_listList);
        report_listList = NULL;
    }
    if (event_subs_sync_info_local_nonprim) {
        OpenAPI_amf_event_subs_sync_info_free(event_subs_sync_info_local_nonprim);
        event_subs_sync_info_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_amf_event_notification_t *OpenAPI_amf_event_notification_copy(OpenAPI_amf_event_notification_t *dst, OpenAPI_amf_event_notification_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_amf_event_notification_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_amf_event_notification_convertToJSON() failed");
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

    OpenAPI_amf_event_notification_free(dst);
    dst = OpenAPI_amf_event_notification_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

