
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "idle_status_indication.h"

OpenAPI_idle_status_indication_t *OpenAPI_idle_status_indication_create(
    char *time_stamp,
    bool is_active_time,
    int active_time,
    bool is_subs_reg_timer,
    int subs_reg_timer,
    bool is_edrx_cycle_length,
    int edrx_cycle_length,
    bool is_suggested_num_of_dl_packets,
    int suggested_num_of_dl_packets
)
{
    OpenAPI_idle_status_indication_t *idle_status_indication_local_var = ogs_malloc(sizeof(OpenAPI_idle_status_indication_t));
    ogs_assert(idle_status_indication_local_var);

    idle_status_indication_local_var->time_stamp = time_stamp;
    idle_status_indication_local_var->is_active_time = is_active_time;
    idle_status_indication_local_var->active_time = active_time;
    idle_status_indication_local_var->is_subs_reg_timer = is_subs_reg_timer;
    idle_status_indication_local_var->subs_reg_timer = subs_reg_timer;
    idle_status_indication_local_var->is_edrx_cycle_length = is_edrx_cycle_length;
    idle_status_indication_local_var->edrx_cycle_length = edrx_cycle_length;
    idle_status_indication_local_var->is_suggested_num_of_dl_packets = is_suggested_num_of_dl_packets;
    idle_status_indication_local_var->suggested_num_of_dl_packets = suggested_num_of_dl_packets;

    return idle_status_indication_local_var;
}

void OpenAPI_idle_status_indication_free(OpenAPI_idle_status_indication_t *idle_status_indication)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == idle_status_indication) {
        return;
    }
    if (idle_status_indication->time_stamp) {
        ogs_free(idle_status_indication->time_stamp);
        idle_status_indication->time_stamp = NULL;
    }
    ogs_free(idle_status_indication);
}

cJSON *OpenAPI_idle_status_indication_convertToJSON(OpenAPI_idle_status_indication_t *idle_status_indication)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (idle_status_indication == NULL) {
        ogs_error("OpenAPI_idle_status_indication_convertToJSON() failed [IdleStatusIndication]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (idle_status_indication->time_stamp) {
    if (cJSON_AddStringToObject(item, "timeStamp", idle_status_indication->time_stamp) == NULL) {
        ogs_error("OpenAPI_idle_status_indication_convertToJSON() failed [time_stamp]");
        goto end;
    }
    }

    if (idle_status_indication->is_active_time) {
    if (cJSON_AddNumberToObject(item, "activeTime", idle_status_indication->active_time) == NULL) {
        ogs_error("OpenAPI_idle_status_indication_convertToJSON() failed [active_time]");
        goto end;
    }
    }

    if (idle_status_indication->is_subs_reg_timer) {
    if (cJSON_AddNumberToObject(item, "subsRegTimer", idle_status_indication->subs_reg_timer) == NULL) {
        ogs_error("OpenAPI_idle_status_indication_convertToJSON() failed [subs_reg_timer]");
        goto end;
    }
    }

    if (idle_status_indication->is_edrx_cycle_length) {
    if (cJSON_AddNumberToObject(item, "edrxCycleLength", idle_status_indication->edrx_cycle_length) == NULL) {
        ogs_error("OpenAPI_idle_status_indication_convertToJSON() failed [edrx_cycle_length]");
        goto end;
    }
    }

    if (idle_status_indication->is_suggested_num_of_dl_packets) {
    if (cJSON_AddNumberToObject(item, "suggestedNumOfDlPackets", idle_status_indication->suggested_num_of_dl_packets) == NULL) {
        ogs_error("OpenAPI_idle_status_indication_convertToJSON() failed [suggested_num_of_dl_packets]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_idle_status_indication_t *OpenAPI_idle_status_indication_parseFromJSON(cJSON *idle_status_indicationJSON)
{
    OpenAPI_idle_status_indication_t *idle_status_indication_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *time_stamp = NULL;
    cJSON *active_time = NULL;
    cJSON *subs_reg_timer = NULL;
    cJSON *edrx_cycle_length = NULL;
    cJSON *suggested_num_of_dl_packets = NULL;
    time_stamp = cJSON_GetObjectItemCaseSensitive(idle_status_indicationJSON, "timeStamp");
    if (time_stamp) {
    if (!cJSON_IsString(time_stamp) && !cJSON_IsNull(time_stamp)) {
        ogs_error("OpenAPI_idle_status_indication_parseFromJSON() failed [time_stamp]");
        goto end;
    }
    }

    active_time = cJSON_GetObjectItemCaseSensitive(idle_status_indicationJSON, "activeTime");
    if (active_time) {
    if (!cJSON_IsNumber(active_time)) {
        ogs_error("OpenAPI_idle_status_indication_parseFromJSON() failed [active_time]");
        goto end;
    }
    }

    subs_reg_timer = cJSON_GetObjectItemCaseSensitive(idle_status_indicationJSON, "subsRegTimer");
    if (subs_reg_timer) {
    if (!cJSON_IsNumber(subs_reg_timer)) {
        ogs_error("OpenAPI_idle_status_indication_parseFromJSON() failed [subs_reg_timer]");
        goto end;
    }
    }

    edrx_cycle_length = cJSON_GetObjectItemCaseSensitive(idle_status_indicationJSON, "edrxCycleLength");
    if (edrx_cycle_length) {
    if (!cJSON_IsNumber(edrx_cycle_length)) {
        ogs_error("OpenAPI_idle_status_indication_parseFromJSON() failed [edrx_cycle_length]");
        goto end;
    }
    }

    suggested_num_of_dl_packets = cJSON_GetObjectItemCaseSensitive(idle_status_indicationJSON, "suggestedNumOfDlPackets");
    if (suggested_num_of_dl_packets) {
    if (!cJSON_IsNumber(suggested_num_of_dl_packets)) {
        ogs_error("OpenAPI_idle_status_indication_parseFromJSON() failed [suggested_num_of_dl_packets]");
        goto end;
    }
    }

    idle_status_indication_local_var = OpenAPI_idle_status_indication_create (
        time_stamp && !cJSON_IsNull(time_stamp) ? ogs_strdup(time_stamp->valuestring) : NULL,
        active_time ? true : false,
        active_time ? active_time->valuedouble : 0,
        subs_reg_timer ? true : false,
        subs_reg_timer ? subs_reg_timer->valuedouble : 0,
        edrx_cycle_length ? true : false,
        edrx_cycle_length ? edrx_cycle_length->valuedouble : 0,
        suggested_num_of_dl_packets ? true : false,
        suggested_num_of_dl_packets ? suggested_num_of_dl_packets->valuedouble : 0
    );

    return idle_status_indication_local_var;
end:
    return NULL;
}

OpenAPI_idle_status_indication_t *OpenAPI_idle_status_indication_copy(OpenAPI_idle_status_indication_t *dst, OpenAPI_idle_status_indication_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_idle_status_indication_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_idle_status_indication_convertToJSON() failed");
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

    OpenAPI_idle_status_indication_free(dst);
    dst = OpenAPI_idle_status_indication_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

