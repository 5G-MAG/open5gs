
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "amf_updated_event_subscription.h"

OpenAPI_amf_updated_event_subscription_t *OpenAPI_amf_updated_event_subscription_create(
    OpenAPI_amf_event_subscription_t *subscription,
    OpenAPI_list_t *report_list
)
{
    OpenAPI_amf_updated_event_subscription_t *amf_updated_event_subscription_local_var = ogs_malloc(sizeof(OpenAPI_amf_updated_event_subscription_t));
    ogs_assert(amf_updated_event_subscription_local_var);

    amf_updated_event_subscription_local_var->subscription = subscription;
    amf_updated_event_subscription_local_var->report_list = report_list;

    return amf_updated_event_subscription_local_var;
}

void OpenAPI_amf_updated_event_subscription_free(OpenAPI_amf_updated_event_subscription_t *amf_updated_event_subscription)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == amf_updated_event_subscription) {
        return;
    }
    if (amf_updated_event_subscription->subscription) {
        OpenAPI_amf_event_subscription_free(amf_updated_event_subscription->subscription);
        amf_updated_event_subscription->subscription = NULL;
    }
    if (amf_updated_event_subscription->report_list) {
        OpenAPI_list_for_each(amf_updated_event_subscription->report_list, node) {
            OpenAPI_amf_event_report_free(node->data);
        }
        OpenAPI_list_free(amf_updated_event_subscription->report_list);
        amf_updated_event_subscription->report_list = NULL;
    }
    ogs_free(amf_updated_event_subscription);
}

cJSON *OpenAPI_amf_updated_event_subscription_convertToJSON(OpenAPI_amf_updated_event_subscription_t *amf_updated_event_subscription)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (amf_updated_event_subscription == NULL) {
        ogs_error("OpenAPI_amf_updated_event_subscription_convertToJSON() failed [AmfUpdatedEventSubscription]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!amf_updated_event_subscription->subscription) {
        ogs_error("OpenAPI_amf_updated_event_subscription_convertToJSON() failed [subscription]");
        return NULL;
    }
    cJSON *subscription_local_JSON = OpenAPI_amf_event_subscription_convertToJSON(amf_updated_event_subscription->subscription);
    if (subscription_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_updated_event_subscription_convertToJSON() failed [subscription]");
        goto end;
    }
    cJSON_AddItemToObject(item, "subscription", subscription_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_updated_event_subscription_convertToJSON() failed [subscription]");
        goto end;
    }

    if (amf_updated_event_subscription->report_list) {
    cJSON *report_listList = cJSON_AddArrayToObject(item, "reportList");
    if (report_listList == NULL) {
        ogs_error("OpenAPI_amf_updated_event_subscription_convertToJSON() failed [report_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_updated_event_subscription->report_list, node) {
        cJSON *itemLocal = OpenAPI_amf_event_report_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_updated_event_subscription_convertToJSON() failed [report_list]");
            goto end;
        }
        cJSON_AddItemToArray(report_listList, itemLocal);
    }
    }

end:
    return item;
}

OpenAPI_amf_updated_event_subscription_t *OpenAPI_amf_updated_event_subscription_parseFromJSON(cJSON *amf_updated_event_subscriptionJSON)
{
    OpenAPI_amf_updated_event_subscription_t *amf_updated_event_subscription_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *subscription = NULL;
    OpenAPI_amf_event_subscription_t *subscription_local_nonprim = NULL;
    cJSON *report_list = NULL;
    OpenAPI_list_t *report_listList = NULL;
    subscription = cJSON_GetObjectItemCaseSensitive(amf_updated_event_subscriptionJSON, "subscription");
    if (!subscription) {
        ogs_error("OpenAPI_amf_updated_event_subscription_parseFromJSON() failed [subscription]");
        goto end;
    }
    subscription_local_nonprim = OpenAPI_amf_event_subscription_parseFromJSON(subscription);
    if (!subscription_local_nonprim) {
        ogs_error("OpenAPI_amf_event_subscription_parseFromJSON failed [subscription]");
        goto end;
    }

    report_list = cJSON_GetObjectItemCaseSensitive(amf_updated_event_subscriptionJSON, "reportList");
    if (report_list) {
        cJSON *report_list_local = NULL;
        if (!cJSON_IsArray(report_list)) {
            ogs_error("OpenAPI_amf_updated_event_subscription_parseFromJSON() failed [report_list]");
            goto end;
        }

        report_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(report_list_local, report_list) {
            if (!cJSON_IsObject(report_list_local)) {
                ogs_error("OpenAPI_amf_updated_event_subscription_parseFromJSON() failed [report_list]");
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

    amf_updated_event_subscription_local_var = OpenAPI_amf_updated_event_subscription_create (
        subscription_local_nonprim,
        report_list ? report_listList : NULL
    );

    return amf_updated_event_subscription_local_var;
end:
    if (subscription_local_nonprim) {
        OpenAPI_amf_event_subscription_free(subscription_local_nonprim);
        subscription_local_nonprim = NULL;
    }
    if (report_listList) {
        OpenAPI_list_for_each(report_listList, node) {
            OpenAPI_amf_event_report_free(node->data);
        }
        OpenAPI_list_free(report_listList);
        report_listList = NULL;
    }
    return NULL;
}

OpenAPI_amf_updated_event_subscription_t *OpenAPI_amf_updated_event_subscription_copy(OpenAPI_amf_updated_event_subscription_t *dst, OpenAPI_amf_updated_event_subscription_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_amf_updated_event_subscription_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_amf_updated_event_subscription_convertToJSON() failed");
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

    OpenAPI_amf_updated_event_subscription_free(dst);
    dst = OpenAPI_amf_updated_event_subscription_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

