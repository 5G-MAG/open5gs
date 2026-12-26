
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "model_5_gs_user_state_info.h"

OpenAPI_model_5_gs_user_state_info_t *OpenAPI_model_5_gs_user_state_info_create(
    OpenAPI_model_5_gs_user_state_e _5gs_user_state,
    OpenAPI_access_type_e access_type
)
{
    OpenAPI_model_5_gs_user_state_info_t *model_5_gs_user_state_info_local_var = ogs_malloc(sizeof(OpenAPI_model_5_gs_user_state_info_t));
    ogs_assert(model_5_gs_user_state_info_local_var);

    model_5_gs_user_state_info_local_var->_5gs_user_state = _5gs_user_state;
    model_5_gs_user_state_info_local_var->access_type = access_type;

    return model_5_gs_user_state_info_local_var;
}

void OpenAPI_model_5_gs_user_state_info_free(OpenAPI_model_5_gs_user_state_info_t *model_5_gs_user_state_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == model_5_gs_user_state_info) {
        return;
    }
    ogs_free(model_5_gs_user_state_info);
}

cJSON *OpenAPI_model_5_gs_user_state_info_convertToJSON(OpenAPI_model_5_gs_user_state_info_t *model_5_gs_user_state_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (model_5_gs_user_state_info == NULL) {
        ogs_error("OpenAPI_model_5_gs_user_state_info_convertToJSON() failed [5GsUserStateInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (model_5_gs_user_state_info->_5gs_user_state == OpenAPI_model_5_gs_user_state_NULL) {
        ogs_error("OpenAPI_model_5_gs_user_state_info_convertToJSON() failed [_5gs_user_state]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "5gsUserState", OpenAPI_model_5_gs_user_state_ToString(model_5_gs_user_state_info->_5gs_user_state)) == NULL) {
        ogs_error("OpenAPI_model_5_gs_user_state_info_convertToJSON() failed [_5gs_user_state]");
        goto end;
    }

    if (model_5_gs_user_state_info->access_type == OpenAPI_access_type_NULL) {
        ogs_error("OpenAPI_model_5_gs_user_state_info_convertToJSON() failed [access_type]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "accessType", OpenAPI_access_type_ToString(model_5_gs_user_state_info->access_type)) == NULL) {
        ogs_error("OpenAPI_model_5_gs_user_state_info_convertToJSON() failed [access_type]");
        goto end;
    }

end:
    return item;
}

OpenAPI_model_5_gs_user_state_info_t *OpenAPI_model_5_gs_user_state_info_parseFromJSON(cJSON *model_5_gs_user_state_infoJSON)
{
    OpenAPI_model_5_gs_user_state_info_t *model_5_gs_user_state_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *_5gs_user_state = NULL;
    OpenAPI_model_5_gs_user_state_e _5gs_user_stateVariable = 0;
    cJSON *access_type = NULL;
    OpenAPI_access_type_e access_typeVariable = 0;
    _5gs_user_state = cJSON_GetObjectItemCaseSensitive(model_5_gs_user_state_infoJSON, "5gsUserState");
    if (!_5gs_user_state) {
        ogs_error("OpenAPI_model_5_gs_user_state_info_parseFromJSON() failed [_5gs_user_state]");
        goto end;
    }
    if (!cJSON_IsString(_5gs_user_state)) {
        ogs_error("OpenAPI_model_5_gs_user_state_info_parseFromJSON() failed [_5gs_user_state]");
        goto end;
    }
    _5gs_user_stateVariable = OpenAPI_model_5_gs_user_state_FromString(_5gs_user_state->valuestring);

    access_type = cJSON_GetObjectItemCaseSensitive(model_5_gs_user_state_infoJSON, "accessType");
    if (!access_type) {
        ogs_error("OpenAPI_model_5_gs_user_state_info_parseFromJSON() failed [access_type]");
        goto end;
    }
    if (!cJSON_IsString(access_type)) {
        ogs_error("OpenAPI_model_5_gs_user_state_info_parseFromJSON() failed [access_type]");
        goto end;
    }
    access_typeVariable = OpenAPI_access_type_FromString(access_type->valuestring);

    model_5_gs_user_state_info_local_var = OpenAPI_model_5_gs_user_state_info_create (
        _5gs_user_stateVariable,
        access_typeVariable
    );

    return model_5_gs_user_state_info_local_var;
end:
    return NULL;
}

OpenAPI_model_5_gs_user_state_info_t *OpenAPI_model_5_gs_user_state_info_copy(OpenAPI_model_5_gs_user_state_info_t *dst, OpenAPI_model_5_gs_user_state_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_model_5_gs_user_state_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_model_5_gs_user_state_info_convertToJSON() failed");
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

    OpenAPI_model_5_gs_user_state_info_free(dst);
    dst = OpenAPI_model_5_gs_user_state_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

