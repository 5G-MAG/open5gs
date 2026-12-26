
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "amf_event_state.h"

OpenAPI_amf_event_state_t *OpenAPI_amf_event_state_create(
    int active,
    bool is_remain_reports,
    int remain_reports,
    bool is_remain_duration,
    int remain_duration
)
{
    OpenAPI_amf_event_state_t *amf_event_state_local_var = ogs_malloc(sizeof(OpenAPI_amf_event_state_t));
    ogs_assert(amf_event_state_local_var);

    amf_event_state_local_var->active = active;
    amf_event_state_local_var->is_remain_reports = is_remain_reports;
    amf_event_state_local_var->remain_reports = remain_reports;
    amf_event_state_local_var->is_remain_duration = is_remain_duration;
    amf_event_state_local_var->remain_duration = remain_duration;

    return amf_event_state_local_var;
}

void OpenAPI_amf_event_state_free(OpenAPI_amf_event_state_t *amf_event_state)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == amf_event_state) {
        return;
    }
    ogs_free(amf_event_state);
}

cJSON *OpenAPI_amf_event_state_convertToJSON(OpenAPI_amf_event_state_t *amf_event_state)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (amf_event_state == NULL) {
        ogs_error("OpenAPI_amf_event_state_convertToJSON() failed [AmfEventState]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (cJSON_AddBoolToObject(item, "active", amf_event_state->active) == NULL) {
        ogs_error("OpenAPI_amf_event_state_convertToJSON() failed [active]");
        goto end;
    }

    if (amf_event_state->is_remain_reports) {
    if (cJSON_AddNumberToObject(item, "remainReports", amf_event_state->remain_reports) == NULL) {
        ogs_error("OpenAPI_amf_event_state_convertToJSON() failed [remain_reports]");
        goto end;
    }
    }

    if (amf_event_state->is_remain_duration) {
    if (cJSON_AddNumberToObject(item, "remainDuration", amf_event_state->remain_duration) == NULL) {
        ogs_error("OpenAPI_amf_event_state_convertToJSON() failed [remain_duration]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_amf_event_state_t *OpenAPI_amf_event_state_parseFromJSON(cJSON *amf_event_stateJSON)
{
    OpenAPI_amf_event_state_t *amf_event_state_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *active = NULL;
    cJSON *remain_reports = NULL;
    cJSON *remain_duration = NULL;
    active = cJSON_GetObjectItemCaseSensitive(amf_event_stateJSON, "active");
    if (!active) {
        ogs_error("OpenAPI_amf_event_state_parseFromJSON() failed [active]");
        goto end;
    }
    if (!cJSON_IsBool(active)) {
        ogs_error("OpenAPI_amf_event_state_parseFromJSON() failed [active]");
        goto end;
    }

    remain_reports = cJSON_GetObjectItemCaseSensitive(amf_event_stateJSON, "remainReports");
    if (remain_reports) {
    if (!cJSON_IsNumber(remain_reports)) {
        ogs_error("OpenAPI_amf_event_state_parseFromJSON() failed [remain_reports]");
        goto end;
    }
    }

    remain_duration = cJSON_GetObjectItemCaseSensitive(amf_event_stateJSON, "remainDuration");
    if (remain_duration) {
    if (!cJSON_IsNumber(remain_duration)) {
        ogs_error("OpenAPI_amf_event_state_parseFromJSON() failed [remain_duration]");
        goto end;
    }
    }

    amf_event_state_local_var = OpenAPI_amf_event_state_create (
        
        active->valueint,
        remain_reports ? true : false,
        remain_reports ? remain_reports->valuedouble : 0,
        remain_duration ? true : false,
        remain_duration ? remain_duration->valuedouble : 0
    );

    return amf_event_state_local_var;
end:
    return NULL;
}

OpenAPI_amf_event_state_t *OpenAPI_amf_event_state_copy(OpenAPI_amf_event_state_t *dst, OpenAPI_amf_event_state_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_amf_event_state_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_amf_event_state_convertToJSON() failed");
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

    OpenAPI_amf_event_state_free(dst);
    dst = OpenAPI_amf_event_state_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

