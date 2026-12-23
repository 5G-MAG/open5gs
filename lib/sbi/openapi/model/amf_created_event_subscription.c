
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "amf_created_event_subscription.h"

OpenAPI_amf_created_event_subscription_t *OpenAPI_amf_created_event_subscription_create(
    OpenAPI_amf_event_subscription_t *subscription,
    char *subscription_id,
    OpenAPI_list_t *report_list,
    char *supported_features
)
{
    OpenAPI_amf_created_event_subscription_t *amf_created_event_subscription_local_var = ogs_malloc(sizeof(OpenAPI_amf_created_event_subscription_t));
    ogs_assert(amf_created_event_subscription_local_var);

    amf_created_event_subscription_local_var->subscription = subscription;
    amf_created_event_subscription_local_var->subscription_id = subscription_id;
    amf_created_event_subscription_local_var->report_list = report_list;
    amf_created_event_subscription_local_var->supported_features = supported_features;

    return amf_created_event_subscription_local_var;
}

void OpenAPI_amf_created_event_subscription_free(OpenAPI_amf_created_event_subscription_t *amf_created_event_subscription)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == amf_created_event_subscription) {
        return;
    }
    if (amf_created_event_subscription->subscription) {
        OpenAPI_amf_event_subscription_free(amf_created_event_subscription->subscription);
        amf_created_event_subscription->subscription = NULL;
    }
    if (amf_created_event_subscription->subscription_id) {
        ogs_free(amf_created_event_subscription->subscription_id);
        amf_created_event_subscription->subscription_id = NULL;
    }
    if (amf_created_event_subscription->report_list) {
        OpenAPI_list_for_each(amf_created_event_subscription->report_list, node) {
            OpenAPI_amf_event_report_free(node->data);
        }
        OpenAPI_list_free(amf_created_event_subscription->report_list);
        amf_created_event_subscription->report_list = NULL;
    }
    if (amf_created_event_subscription->supported_features) {
        ogs_free(amf_created_event_subscription->supported_features);
        amf_created_event_subscription->supported_features = NULL;
    }
    ogs_free(amf_created_event_subscription);
}

cJSON *OpenAPI_amf_created_event_subscription_convertToJSON(OpenAPI_amf_created_event_subscription_t *amf_created_event_subscription)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (amf_created_event_subscription == NULL) {
        ogs_error("OpenAPI_amf_created_event_subscription_convertToJSON() failed [AmfCreatedEventSubscription]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!amf_created_event_subscription->subscription) {
        ogs_error("OpenAPI_amf_created_event_subscription_convertToJSON() failed [subscription]");
        return NULL;
    }
    cJSON *subscription_local_JSON = OpenAPI_amf_event_subscription_convertToJSON(amf_created_event_subscription->subscription);
    if (subscription_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_created_event_subscription_convertToJSON() failed [subscription]");
        goto end;
    }
    cJSON_AddItemToObject(item, "subscription", subscription_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_created_event_subscription_convertToJSON() failed [subscription]");
        goto end;
    }

    if (!amf_created_event_subscription->subscription_id) {
        ogs_error("OpenAPI_amf_created_event_subscription_convertToJSON() failed [subscription_id]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "subscriptionId", amf_created_event_subscription->subscription_id) == NULL) {
        ogs_error("OpenAPI_amf_created_event_subscription_convertToJSON() failed [subscription_id]");
        goto end;
    }

    if (amf_created_event_subscription->report_list) {
    cJSON *report_listList = cJSON_AddArrayToObject(item, "reportList");
    if (report_listList == NULL) {
        ogs_error("OpenAPI_amf_created_event_subscription_convertToJSON() failed [report_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_created_event_subscription->report_list, node) {
        cJSON *itemLocal = OpenAPI_amf_event_report_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_created_event_subscription_convertToJSON() failed [report_list]");
            goto end;
        }
        cJSON_AddItemToArray(report_listList, itemLocal);
    }
    }

    if (amf_created_event_subscription->supported_features) {
    if (cJSON_AddStringToObject(item, "supportedFeatures", amf_created_event_subscription->supported_features) == NULL) {
        ogs_error("OpenAPI_amf_created_event_subscription_convertToJSON() failed [supported_features]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_amf_created_event_subscription_t *OpenAPI_amf_created_event_subscription_parseFromJSON(cJSON *amf_created_event_subscriptionJSON)
{
    OpenAPI_amf_created_event_subscription_t *amf_created_event_subscription_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *subscription = NULL;
    OpenAPI_amf_event_subscription_t *subscription_local_nonprim = NULL;
    cJSON *subscription_id = NULL;
    cJSON *report_list = NULL;
    OpenAPI_list_t *report_listList = NULL;
    cJSON *supported_features = NULL;
    subscription = cJSON_GetObjectItemCaseSensitive(amf_created_event_subscriptionJSON, "subscription");
    if (!subscription) {
        ogs_error("OpenAPI_amf_created_event_subscription_parseFromJSON() failed [subscription]");
        goto end;
    }
    subscription_local_nonprim = OpenAPI_amf_event_subscription_parseFromJSON(subscription);
    if (!subscription_local_nonprim) {
        ogs_error("OpenAPI_amf_event_subscription_parseFromJSON failed [subscription]");
        goto end;
    }

    subscription_id = cJSON_GetObjectItemCaseSensitive(amf_created_event_subscriptionJSON, "subscriptionId");
    if (!subscription_id) {
        ogs_error("OpenAPI_amf_created_event_subscription_parseFromJSON() failed [subscription_id]");
        goto end;
    }
    if (!cJSON_IsString(subscription_id)) {
        ogs_error("OpenAPI_amf_created_event_subscription_parseFromJSON() failed [subscription_id]");
        goto end;
    }

    report_list = cJSON_GetObjectItemCaseSensitive(amf_created_event_subscriptionJSON, "reportList");
    if (report_list) {
        cJSON *report_list_local = NULL;
        if (!cJSON_IsArray(report_list)) {
            ogs_error("OpenAPI_amf_created_event_subscription_parseFromJSON() failed [report_list]");
            goto end;
        }

        report_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(report_list_local, report_list) {
            if (!cJSON_IsObject(report_list_local)) {
                ogs_error("OpenAPI_amf_created_event_subscription_parseFromJSON() failed [report_list]");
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

    supported_features = cJSON_GetObjectItemCaseSensitive(amf_created_event_subscriptionJSON, "supportedFeatures");
    if (supported_features) {
    if (!cJSON_IsString(supported_features) && !cJSON_IsNull(supported_features)) {
        ogs_error("OpenAPI_amf_created_event_subscription_parseFromJSON() failed [supported_features]");
        goto end;
    }
    }

    amf_created_event_subscription_local_var = OpenAPI_amf_created_event_subscription_create (
        subscription_local_nonprim,
        ogs_strdup(subscription_id->valuestring),
        report_list ? report_listList : NULL,
        supported_features && !cJSON_IsNull(supported_features) ? ogs_strdup(supported_features->valuestring) : NULL
    );

    return amf_created_event_subscription_local_var;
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

OpenAPI_amf_created_event_subscription_t *OpenAPI_amf_created_event_subscription_copy(OpenAPI_amf_created_event_subscription_t *dst, OpenAPI_amf_created_event_subscription_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_amf_created_event_subscription_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_amf_created_event_subscription_convertToJSON() failed");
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

    OpenAPI_amf_created_event_subscription_free(dst);
    dst = OpenAPI_amf_created_event_subscription_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

