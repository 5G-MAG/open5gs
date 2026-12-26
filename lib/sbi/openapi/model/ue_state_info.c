
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "ue_state_info.h"

OpenAPI_ue_state_info_t *OpenAPI_ue_state_info_create(
    OpenAPI_state_change_type_e state_change_type,
    bool is_count,
    int count
)
{
    OpenAPI_ue_state_info_t *ue_state_info_local_var = ogs_malloc(sizeof(OpenAPI_ue_state_info_t));
    ogs_assert(ue_state_info_local_var);

    ue_state_info_local_var->state_change_type = state_change_type;
    ue_state_info_local_var->is_count = is_count;
    ue_state_info_local_var->count = count;

    return ue_state_info_local_var;
}

void OpenAPI_ue_state_info_free(OpenAPI_ue_state_info_t *ue_state_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == ue_state_info) {
        return;
    }
    ogs_free(ue_state_info);
}

cJSON *OpenAPI_ue_state_info_convertToJSON(OpenAPI_ue_state_info_t *ue_state_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (ue_state_info == NULL) {
        ogs_error("OpenAPI_ue_state_info_convertToJSON() failed [UeStateInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (ue_state_info->state_change_type != OpenAPI_state_change_type_NULL) {
    if (cJSON_AddStringToObject(item, "stateChangeType", OpenAPI_state_change_type_ToString(ue_state_info->state_change_type)) == NULL) {
        ogs_error("OpenAPI_ue_state_info_convertToJSON() failed [state_change_type]");
        goto end;
    }
    }

    if (ue_state_info->is_count) {
    if (cJSON_AddNumberToObject(item, "count", ue_state_info->count) == NULL) {
        ogs_error("OpenAPI_ue_state_info_convertToJSON() failed [count]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_ue_state_info_t *OpenAPI_ue_state_info_parseFromJSON(cJSON *ue_state_infoJSON)
{
    OpenAPI_ue_state_info_t *ue_state_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *state_change_type = NULL;
    OpenAPI_state_change_type_e state_change_typeVariable = 0;
    cJSON *count = NULL;
    state_change_type = cJSON_GetObjectItemCaseSensitive(ue_state_infoJSON, "stateChangeType");
    if (state_change_type) {
    if (!cJSON_IsString(state_change_type)) {
        ogs_error("OpenAPI_ue_state_info_parseFromJSON() failed [state_change_type]");
        goto end;
    }
    state_change_typeVariable = OpenAPI_state_change_type_FromString(state_change_type->valuestring);
    }

    count = cJSON_GetObjectItemCaseSensitive(ue_state_infoJSON, "count");
    if (count) {
    if (!cJSON_IsNumber(count)) {
        ogs_error("OpenAPI_ue_state_info_parseFromJSON() failed [count]");
        goto end;
    }
    }

    ue_state_info_local_var = OpenAPI_ue_state_info_create (
        state_change_type ? state_change_typeVariable : 0,
        count ? true : false,
        count ? count->valuedouble : 0
    );

    return ue_state_info_local_var;
end:
    return NULL;
}

OpenAPI_ue_state_info_t *OpenAPI_ue_state_info_copy(OpenAPI_ue_state_info_t *dst, OpenAPI_ue_state_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_ue_state_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_ue_state_info_convertToJSON() failed");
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

    OpenAPI_ue_state_info_free(dst);
    dst = OpenAPI_ue_state_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

