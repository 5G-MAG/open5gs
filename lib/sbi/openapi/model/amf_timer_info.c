
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "amf_timer_info.h"

OpenAPI_amf_timer_info_t *OpenAPI_amf_timer_info_create(
    char *amf_timer_type,
    bool is_timer_duration,
    int timer_duration
)
{
    OpenAPI_amf_timer_info_t *amf_timer_info_local_var = ogs_malloc(sizeof(OpenAPI_amf_timer_info_t));
    ogs_assert(amf_timer_info_local_var);

    amf_timer_info_local_var->amf_timer_type = amf_timer_type;
    amf_timer_info_local_var->is_timer_duration = is_timer_duration;
    amf_timer_info_local_var->timer_duration = timer_duration;

    return amf_timer_info_local_var;
}

void OpenAPI_amf_timer_info_free(OpenAPI_amf_timer_info_t *amf_timer_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == amf_timer_info) {
        return;
    }
    if (amf_timer_info->amf_timer_type) {
        ogs_free(amf_timer_info->amf_timer_type);
        amf_timer_info->amf_timer_type = NULL;
    }
    ogs_free(amf_timer_info);
}

cJSON *OpenAPI_amf_timer_info_convertToJSON(OpenAPI_amf_timer_info_t *amf_timer_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (amf_timer_info == NULL) {
        ogs_error("OpenAPI_amf_timer_info_convertToJSON() failed [AmfTimerInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (amf_timer_info->amf_timer_type) {
    if (cJSON_AddStringToObject(item, "amfTimerType", amf_timer_info->amf_timer_type) == NULL) {
        ogs_error("OpenAPI_amf_timer_info_convertToJSON() failed [amf_timer_type]");
        goto end;
    }
    }

    if (amf_timer_info->is_timer_duration) {
    if (cJSON_AddNumberToObject(item, "timerDuration", amf_timer_info->timer_duration) == NULL) {
        ogs_error("OpenAPI_amf_timer_info_convertToJSON() failed [timer_duration]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_amf_timer_info_t *OpenAPI_amf_timer_info_parseFromJSON(cJSON *amf_timer_infoJSON)
{
    OpenAPI_amf_timer_info_t *amf_timer_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *amf_timer_type = NULL;
    cJSON *timer_duration = NULL;
    amf_timer_type = cJSON_GetObjectItemCaseSensitive(amf_timer_infoJSON, "amfTimerType");
    if (amf_timer_type) {
    if (!cJSON_IsString(amf_timer_type) && !cJSON_IsNull(amf_timer_type)) {
        ogs_error("OpenAPI_amf_timer_info_parseFromJSON() failed [amf_timer_type]");
        goto end;
    }
    }

    timer_duration = cJSON_GetObjectItemCaseSensitive(amf_timer_infoJSON, "timerDuration");
    if (timer_duration) {
    if (!cJSON_IsNumber(timer_duration)) {
        ogs_error("OpenAPI_amf_timer_info_parseFromJSON() failed [timer_duration]");
        goto end;
    }
    }

    amf_timer_info_local_var = OpenAPI_amf_timer_info_create (
        amf_timer_type && !cJSON_IsNull(amf_timer_type) ? ogs_strdup(amf_timer_type->valuestring) : NULL,
        timer_duration ? true : false,
        timer_duration ? timer_duration->valuedouble : 0
    );

    return amf_timer_info_local_var;
end:
    return NULL;
}

OpenAPI_amf_timer_info_t *OpenAPI_amf_timer_info_copy(OpenAPI_amf_timer_info_t *dst, OpenAPI_amf_timer_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_amf_timer_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_amf_timer_info_convertToJSON() failed");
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

    OpenAPI_amf_timer_info_free(dst);
    dst = OpenAPI_amf_timer_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

