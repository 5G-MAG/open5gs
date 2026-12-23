
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "amf_update_event_subscription_item.h"

char *OpenAPI_opamf_update_event_subscription_item_ToString(OpenAPI_amf_update_event_subscription_item_op_e op)
{
    const char *opArray[] =  { "NULL", "add", "remove", "replace" };
    size_t sizeofArray = sizeof(opArray) / sizeof(opArray[0]);
    if (op < sizeofArray)
        return (char *)opArray[op];
    else
        return (char *)"Unknown";
}

OpenAPI_amf_update_event_subscription_item_op_e OpenAPI_opamf_update_event_subscription_item_FromString(char* op)
{
    int stringToReturn = 0;
    const char *opArray[] =  { "NULL", "add", "remove", "replace" };
    size_t sizeofArray = sizeof(opArray) / sizeof(opArray[0]);
    while (stringToReturn < sizeofArray) {
        if (strcmp(op, opArray[stringToReturn]) == 0) {
            return stringToReturn;
        }
        stringToReturn++;
    }
    return 0;
}
OpenAPI_amf_update_event_subscription_item_t *OpenAPI_amf_update_event_subscription_item_create(
    OpenAPI_amf_update_event_subscription_item_op_e op,
    char *path,
    bool is_value_null,
    OpenAPI_any_type_t *value
)
{
    OpenAPI_amf_update_event_subscription_item_t *amf_update_event_subscription_item_local_var = ogs_malloc(sizeof(OpenAPI_amf_update_event_subscription_item_t));
    ogs_assert(amf_update_event_subscription_item_local_var);

    amf_update_event_subscription_item_local_var->op = op;
    amf_update_event_subscription_item_local_var->path = path;
    amf_update_event_subscription_item_local_var->is_value_null = is_value_null;
    amf_update_event_subscription_item_local_var->value = value;

    return amf_update_event_subscription_item_local_var;
}

void OpenAPI_amf_update_event_subscription_item_free(OpenAPI_amf_update_event_subscription_item_t *amf_update_event_subscription_item)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == amf_update_event_subscription_item) {
        return;
    }
    if (amf_update_event_subscription_item->path) {
        ogs_free(amf_update_event_subscription_item->path);
        amf_update_event_subscription_item->path = NULL;
    }
    if (amf_update_event_subscription_item->value) {
        OpenAPI_any_type_free(amf_update_event_subscription_item->value);
        amf_update_event_subscription_item->value = NULL;
    }
    ogs_free(amf_update_event_subscription_item);
}

cJSON *OpenAPI_amf_update_event_subscription_item_convertToJSON(OpenAPI_amf_update_event_subscription_item_t *amf_update_event_subscription_item)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (amf_update_event_subscription_item == NULL) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_convertToJSON() failed [AmfUpdateEventSubscriptionItem]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (amf_update_event_subscription_item->op == OpenAPI_amf_update_event_subscription_item_OP_NULL) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_convertToJSON() failed [op]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "op", OpenAPI_opamf_update_event_subscription_item_ToString(amf_update_event_subscription_item->op)) == NULL) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_convertToJSON() failed [op]");
        goto end;
    }

    if (!amf_update_event_subscription_item->path) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_convertToJSON() failed [path]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "path", amf_update_event_subscription_item->path) == NULL) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_convertToJSON() failed [path]");
        goto end;
    }

    if (amf_update_event_subscription_item->value) {
    cJSON *value_object = OpenAPI_any_type_convertToJSON(amf_update_event_subscription_item->value);
    if (value_object == NULL) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_convertToJSON() failed [value]");
        goto end;
    }
    cJSON_AddItemToObject(item, "value", value_object);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_convertToJSON() failed [value]");
        goto end;
    }
    } else if (amf_update_event_subscription_item->is_value_null) {
        if (cJSON_AddNullToObject(item, "value") == NULL) {
            ogs_error("OpenAPI_amf_update_event_subscription_item_convertToJSON() failed [value]");
            goto end;
        }
    }

end:
    return item;
}

OpenAPI_amf_update_event_subscription_item_t *OpenAPI_amf_update_event_subscription_item_parseFromJSON(cJSON *amf_update_event_subscription_itemJSON)
{
    OpenAPI_amf_update_event_subscription_item_t *amf_update_event_subscription_item_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *op = NULL;
    OpenAPI_amf_update_event_subscription_item_op_e opVariable = 0;
    cJSON *path = NULL;
    cJSON *value = NULL;
    OpenAPI_any_type_t *value_local_object = NULL;
    op = cJSON_GetObjectItemCaseSensitive(amf_update_event_subscription_itemJSON, "op");
    if (!op) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_parseFromJSON() failed [op]");
        goto end;
    }
    if (!cJSON_IsString(op)) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_parseFromJSON() failed [op]");
        goto end;
    }
    opVariable = OpenAPI_opamf_update_event_subscription_item_FromString(op->valuestring);

    path = cJSON_GetObjectItemCaseSensitive(amf_update_event_subscription_itemJSON, "path");
    if (!path) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_parseFromJSON() failed [path]");
        goto end;
    }
    if (!cJSON_IsString(path)) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_parseFromJSON() failed [path]");
        goto end;
    }

    value = cJSON_GetObjectItemCaseSensitive(amf_update_event_subscription_itemJSON, "value");
    if (value) {
    if (!cJSON_IsNull(value)) {
    value_local_object = OpenAPI_any_type_parseFromJSON(value);
    }
    }

    amf_update_event_subscription_item_local_var = OpenAPI_amf_update_event_subscription_item_create (
        opVariable,
        ogs_strdup(path->valuestring),
        value && cJSON_IsNull(value) ? true : false,
        value ? value_local_object : NULL
    );

    return amf_update_event_subscription_item_local_var;
end:
    if (value_local_object) {
        OpenAPI_any_type_free(value_local_object);
        value_local_object = NULL;
    }
    return NULL;
}

OpenAPI_amf_update_event_subscription_item_t *OpenAPI_amf_update_event_subscription_item_copy(OpenAPI_amf_update_event_subscription_item_t *dst, OpenAPI_amf_update_event_subscription_item_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_amf_update_event_subscription_item_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_amf_update_event_subscription_item_convertToJSON() failed");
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

    OpenAPI_amf_update_event_subscription_item_free(dst);
    dst = OpenAPI_amf_update_event_subscription_item_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

