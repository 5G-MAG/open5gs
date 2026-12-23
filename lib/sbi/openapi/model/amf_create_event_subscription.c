
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "amf_create_event_subscription.h"

OpenAPI_amf_create_event_subscription_t *OpenAPI_amf_create_event_subscription_create(
    OpenAPI_amf_event_subscription_t *subscription,
    char *supported_features,
    OpenAPI_guami_t *old_guami,
    bool is_udr_restart_ind,
    int udr_restart_ind
)
{
    OpenAPI_amf_create_event_subscription_t *amf_create_event_subscription_local_var = ogs_malloc(sizeof(OpenAPI_amf_create_event_subscription_t));
    ogs_assert(amf_create_event_subscription_local_var);

    amf_create_event_subscription_local_var->subscription = subscription;
    amf_create_event_subscription_local_var->supported_features = supported_features;
    amf_create_event_subscription_local_var->old_guami = old_guami;
    amf_create_event_subscription_local_var->is_udr_restart_ind = is_udr_restart_ind;
    amf_create_event_subscription_local_var->udr_restart_ind = udr_restart_ind;

    return amf_create_event_subscription_local_var;
}

void OpenAPI_amf_create_event_subscription_free(OpenAPI_amf_create_event_subscription_t *amf_create_event_subscription)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == amf_create_event_subscription) {
        return;
    }
    if (amf_create_event_subscription->subscription) {
        OpenAPI_amf_event_subscription_free(amf_create_event_subscription->subscription);
        amf_create_event_subscription->subscription = NULL;
    }
    if (amf_create_event_subscription->supported_features) {
        ogs_free(amf_create_event_subscription->supported_features);
        amf_create_event_subscription->supported_features = NULL;
    }
    if (amf_create_event_subscription->old_guami) {
        OpenAPI_guami_free(amf_create_event_subscription->old_guami);
        amf_create_event_subscription->old_guami = NULL;
    }
    ogs_free(amf_create_event_subscription);
}

cJSON *OpenAPI_amf_create_event_subscription_convertToJSON(OpenAPI_amf_create_event_subscription_t *amf_create_event_subscription)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (amf_create_event_subscription == NULL) {
        ogs_error("OpenAPI_amf_create_event_subscription_convertToJSON() failed [AmfCreateEventSubscription]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!amf_create_event_subscription->subscription) {
        ogs_error("OpenAPI_amf_create_event_subscription_convertToJSON() failed [subscription]");
        return NULL;
    }
    cJSON *subscription_local_JSON = OpenAPI_amf_event_subscription_convertToJSON(amf_create_event_subscription->subscription);
    if (subscription_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_create_event_subscription_convertToJSON() failed [subscription]");
        goto end;
    }
    cJSON_AddItemToObject(item, "subscription", subscription_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_create_event_subscription_convertToJSON() failed [subscription]");
        goto end;
    }

    if (amf_create_event_subscription->supported_features) {
    if (cJSON_AddStringToObject(item, "supportedFeatures", amf_create_event_subscription->supported_features) == NULL) {
        ogs_error("OpenAPI_amf_create_event_subscription_convertToJSON() failed [supported_features]");
        goto end;
    }
    }

    if (amf_create_event_subscription->old_guami) {
    cJSON *old_guami_local_JSON = OpenAPI_guami_convertToJSON(amf_create_event_subscription->old_guami);
    if (old_guami_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_create_event_subscription_convertToJSON() failed [old_guami]");
        goto end;
    }
    cJSON_AddItemToObject(item, "oldGuami", old_guami_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_create_event_subscription_convertToJSON() failed [old_guami]");
        goto end;
    }
    }

    if (amf_create_event_subscription->is_udr_restart_ind) {
    if (cJSON_AddBoolToObject(item, "udrRestartInd", amf_create_event_subscription->udr_restart_ind) == NULL) {
        ogs_error("OpenAPI_amf_create_event_subscription_convertToJSON() failed [udr_restart_ind]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_amf_create_event_subscription_t *OpenAPI_amf_create_event_subscription_parseFromJSON(cJSON *amf_create_event_subscriptionJSON)
{
    OpenAPI_amf_create_event_subscription_t *amf_create_event_subscription_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *subscription = NULL;
    OpenAPI_amf_event_subscription_t *subscription_local_nonprim = NULL;
    cJSON *supported_features = NULL;
    cJSON *old_guami = NULL;
    OpenAPI_guami_t *old_guami_local_nonprim = NULL;
    cJSON *udr_restart_ind = NULL;
    subscription = cJSON_GetObjectItemCaseSensitive(amf_create_event_subscriptionJSON, "subscription");
    if (!subscription) {
        ogs_error("OpenAPI_amf_create_event_subscription_parseFromJSON() failed [subscription]");
        goto end;
    }
    subscription_local_nonprim = OpenAPI_amf_event_subscription_parseFromJSON(subscription);
    if (!subscription_local_nonprim) {
        ogs_error("OpenAPI_amf_event_subscription_parseFromJSON failed [subscription]");
        goto end;
    }

    supported_features = cJSON_GetObjectItemCaseSensitive(amf_create_event_subscriptionJSON, "supportedFeatures");
    if (supported_features) {
    if (!cJSON_IsString(supported_features) && !cJSON_IsNull(supported_features)) {
        ogs_error("OpenAPI_amf_create_event_subscription_parseFromJSON() failed [supported_features]");
        goto end;
    }
    }

    old_guami = cJSON_GetObjectItemCaseSensitive(amf_create_event_subscriptionJSON, "oldGuami");
    if (old_guami) {
    old_guami_local_nonprim = OpenAPI_guami_parseFromJSON(old_guami);
    if (!old_guami_local_nonprim) {
        ogs_error("OpenAPI_guami_parseFromJSON failed [old_guami]");
        goto end;
    }
    }

    udr_restart_ind = cJSON_GetObjectItemCaseSensitive(amf_create_event_subscriptionJSON, "udrRestartInd");
    if (udr_restart_ind) {
    if (!cJSON_IsBool(udr_restart_ind)) {
        ogs_error("OpenAPI_amf_create_event_subscription_parseFromJSON() failed [udr_restart_ind]");
        goto end;
    }
    }

    amf_create_event_subscription_local_var = OpenAPI_amf_create_event_subscription_create (
        subscription_local_nonprim,
        supported_features && !cJSON_IsNull(supported_features) ? ogs_strdup(supported_features->valuestring) : NULL,
        old_guami ? old_guami_local_nonprim : NULL,
        udr_restart_ind ? true : false,
        udr_restart_ind ? udr_restart_ind->valueint : 0
    );

    return amf_create_event_subscription_local_var;
end:
    if (subscription_local_nonprim) {
        OpenAPI_amf_event_subscription_free(subscription_local_nonprim);
        subscription_local_nonprim = NULL;
    }
    if (old_guami_local_nonprim) {
        OpenAPI_guami_free(old_guami_local_nonprim);
        old_guami_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_amf_create_event_subscription_t *OpenAPI_amf_create_event_subscription_copy(OpenAPI_amf_create_event_subscription_t *dst, OpenAPI_amf_create_event_subscription_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_amf_create_event_subscription_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_amf_create_event_subscription_convertToJSON() failed");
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

    OpenAPI_amf_create_event_subscription_free(dst);
    dst = OpenAPI_amf_create_event_subscription_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

