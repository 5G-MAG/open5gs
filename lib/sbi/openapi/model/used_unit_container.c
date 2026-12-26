
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "used_unit_container.h"

OpenAPI_used_unit_container_t *OpenAPI_used_unit_container_create(
    OpenAPI_quota_management_indicator_e quota_management_indicator,
    OpenAPI_list_t *triggers,
    char *trigger_timestamp,
    bool is_time,
    int time,
    bool is_downlink_volume,
    long downlink_volume,
    int local_sequence_number,
    OpenAPI_pdu_container_information_t *p_du_container_information,
    OpenAPI_mbs_container_information_t *m_bs_container_information
)
{
    OpenAPI_used_unit_container_t *used_unit_container_local_var = ogs_malloc(sizeof(OpenAPI_used_unit_container_t));
    ogs_assert(used_unit_container_local_var);

    used_unit_container_local_var->quota_management_indicator = quota_management_indicator;
    used_unit_container_local_var->triggers = triggers;
    used_unit_container_local_var->trigger_timestamp = trigger_timestamp;
    used_unit_container_local_var->is_time = is_time;
    used_unit_container_local_var->time = time;
    used_unit_container_local_var->is_downlink_volume = is_downlink_volume;
    used_unit_container_local_var->downlink_volume = downlink_volume;
    used_unit_container_local_var->local_sequence_number = local_sequence_number;
    used_unit_container_local_var->p_du_container_information = p_du_container_information;
    used_unit_container_local_var->m_bs_container_information = m_bs_container_information;

    return used_unit_container_local_var;
}

void OpenAPI_used_unit_container_free(OpenAPI_used_unit_container_t *used_unit_container)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == used_unit_container) {
        return;
    }
    if (used_unit_container->triggers) {
        OpenAPI_list_for_each(used_unit_container->triggers, node) {
            OpenAPI_trigger_free(node->data);
        }
        OpenAPI_list_free(used_unit_container->triggers);
        used_unit_container->triggers = NULL;
    }
    if (used_unit_container->trigger_timestamp) {
        ogs_free(used_unit_container->trigger_timestamp);
        used_unit_container->trigger_timestamp = NULL;
    }
    if (used_unit_container->p_du_container_information) {
        OpenAPI_pdu_container_information_free(used_unit_container->p_du_container_information);
        used_unit_container->p_du_container_information = NULL;
    }
    if (used_unit_container->m_bs_container_information) {
        OpenAPI_mbs_container_information_free(used_unit_container->m_bs_container_information);
        used_unit_container->m_bs_container_information = NULL;
    }
    ogs_free(used_unit_container);
}

cJSON *OpenAPI_used_unit_container_convertToJSON(OpenAPI_used_unit_container_t *used_unit_container)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (used_unit_container == NULL) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [UsedUnitContainer]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (used_unit_container->quota_management_indicator != OpenAPI_quota_management_indicator_NULL) {
    if (cJSON_AddStringToObject(item, "quotaManagementIndicator", OpenAPI_quota_management_indicator_ToString(used_unit_container->quota_management_indicator)) == NULL) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [quota_management_indicator]");
        goto end;
    }
    }

    if (used_unit_container->triggers) {
    cJSON *triggersList = cJSON_AddArrayToObject(item, "triggers");
    if (triggersList == NULL) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [triggers]");
        goto end;
    }
    OpenAPI_list_for_each(used_unit_container->triggers, node) {
        cJSON *itemLocal = OpenAPI_trigger_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [triggers]");
            goto end;
        }
        cJSON_AddItemToArray(triggersList, itemLocal);
    }
    }

    if (used_unit_container->trigger_timestamp) {
    if (cJSON_AddStringToObject(item, "triggerTimestamp", used_unit_container->trigger_timestamp) == NULL) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [trigger_timestamp]");
        goto end;
    }
    }

    if (used_unit_container->is_time) {
    if (cJSON_AddNumberToObject(item, "time", used_unit_container->time) == NULL) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [time]");
        goto end;
    }
    }

    if (used_unit_container->is_downlink_volume) {
    if (cJSON_AddNumberToObject(item, "downlinkVolume", used_unit_container->downlink_volume) == NULL) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [downlink_volume]");
        goto end;
    }
    }

    if (cJSON_AddNumberToObject(item, "localSequenceNumber", used_unit_container->local_sequence_number) == NULL) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [local_sequence_number]");
        goto end;
    }

    if (used_unit_container->p_du_container_information) {
    cJSON *p_du_container_information_local_JSON = OpenAPI_pdu_container_information_convertToJSON(used_unit_container->p_du_container_information);
    if (p_du_container_information_local_JSON == NULL) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [p_du_container_information]");
        goto end;
    }
    cJSON_AddItemToObject(item, "pDUContainerInformation", p_du_container_information_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [p_du_container_information]");
        goto end;
    }
    }

    if (used_unit_container->m_bs_container_information) {
    cJSON *m_bs_container_information_local_JSON = OpenAPI_mbs_container_information_convertToJSON(used_unit_container->m_bs_container_information);
    if (m_bs_container_information_local_JSON == NULL) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [m_bs_container_information]");
        goto end;
    }
    cJSON_AddItemToObject(item, "mBSContainerInformation", m_bs_container_information_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed [m_bs_container_information]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_used_unit_container_t *OpenAPI_used_unit_container_parseFromJSON(cJSON *used_unit_containerJSON)
{
    OpenAPI_used_unit_container_t *used_unit_container_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *quota_management_indicator = NULL;
    OpenAPI_quota_management_indicator_e quota_management_indicatorVariable = 0;
    cJSON *triggers = NULL;
    OpenAPI_list_t *triggersList = NULL;
    cJSON *trigger_timestamp = NULL;
    cJSON *time = NULL;
    cJSON *downlink_volume = NULL;
    cJSON *local_sequence_number = NULL;
    cJSON *p_du_container_information = NULL;
    OpenAPI_pdu_container_information_t *p_du_container_information_local_nonprim = NULL;
    cJSON *m_bs_container_information = NULL;
    OpenAPI_mbs_container_information_t *m_bs_container_information_local_nonprim = NULL;
    quota_management_indicator = cJSON_GetObjectItemCaseSensitive(used_unit_containerJSON, "quotaManagementIndicator");
    if (quota_management_indicator) {
    if (!cJSON_IsString(quota_management_indicator)) {
        ogs_error("OpenAPI_used_unit_container_parseFromJSON() failed [quota_management_indicator]");
        goto end;
    }
    quota_management_indicatorVariable = OpenAPI_quota_management_indicator_FromString(quota_management_indicator->valuestring);
    }

    triggers = cJSON_GetObjectItemCaseSensitive(used_unit_containerJSON, "triggers");
    if (triggers) {
        cJSON *triggers_local = NULL;
        if (!cJSON_IsArray(triggers)) {
            ogs_error("OpenAPI_used_unit_container_parseFromJSON() failed [triggers]");
            goto end;
        }

        triggersList = OpenAPI_list_create();

        cJSON_ArrayForEach(triggers_local, triggers) {
            if (!cJSON_IsObject(triggers_local)) {
                ogs_error("OpenAPI_used_unit_container_parseFromJSON() failed [triggers]");
                goto end;
            }
            OpenAPI_trigger_t *triggersItem = OpenAPI_trigger_parseFromJSON(triggers_local);
            if (!triggersItem) {
                ogs_error("No triggersItem");
                goto end;
            }
            OpenAPI_list_add(triggersList, triggersItem);
        }
    }

    trigger_timestamp = cJSON_GetObjectItemCaseSensitive(used_unit_containerJSON, "triggerTimestamp");
    if (trigger_timestamp) {
    if (!cJSON_IsString(trigger_timestamp) && !cJSON_IsNull(trigger_timestamp)) {
        ogs_error("OpenAPI_used_unit_container_parseFromJSON() failed [trigger_timestamp]");
        goto end;
    }
    }

    time = cJSON_GetObjectItemCaseSensitive(used_unit_containerJSON, "time");
    if (time) {
    if (!cJSON_IsNumber(time)) {
        ogs_error("OpenAPI_used_unit_container_parseFromJSON() failed [time]");
        goto end;
    }
    }

    downlink_volume = cJSON_GetObjectItemCaseSensitive(used_unit_containerJSON, "downlinkVolume");
    if (downlink_volume) {
    if (!cJSON_IsNumber(downlink_volume)) {
        ogs_error("OpenAPI_used_unit_container_parseFromJSON() failed [downlink_volume]");
        goto end;
    }
    }

    local_sequence_number = cJSON_GetObjectItemCaseSensitive(used_unit_containerJSON, "localSequenceNumber");
    if (!local_sequence_number) {
        ogs_error("OpenAPI_used_unit_container_parseFromJSON() failed [local_sequence_number]");
        goto end;
    }
    if (!cJSON_IsNumber(local_sequence_number)) {
        ogs_error("OpenAPI_used_unit_container_parseFromJSON() failed [local_sequence_number]");
        goto end;
    }

    p_du_container_information = cJSON_GetObjectItemCaseSensitive(used_unit_containerJSON, "pDUContainerInformation");
    if (p_du_container_information) {
    p_du_container_information_local_nonprim = OpenAPI_pdu_container_information_parseFromJSON(p_du_container_information);
    if (!p_du_container_information_local_nonprim) {
        ogs_error("OpenAPI_pdu_container_information_parseFromJSON failed [p_du_container_information]");
        goto end;
    }
    }

    m_bs_container_information = cJSON_GetObjectItemCaseSensitive(used_unit_containerJSON, "mBSContainerInformation");
    if (m_bs_container_information) {
    m_bs_container_information_local_nonprim = OpenAPI_mbs_container_information_parseFromJSON(m_bs_container_information);
    if (!m_bs_container_information_local_nonprim) {
        ogs_error("OpenAPI_mbs_container_information_parseFromJSON failed [m_bs_container_information]");
        goto end;
    }
    }

    used_unit_container_local_var = OpenAPI_used_unit_container_create (
        quota_management_indicator ? quota_management_indicatorVariable : 0,
        triggers ? triggersList : NULL,
        trigger_timestamp && !cJSON_IsNull(trigger_timestamp) ? ogs_strdup(trigger_timestamp->valuestring) : NULL,
        time ? true : false,
        time ? time->valuedouble : 0,
        downlink_volume ? true : false,
        downlink_volume ? downlink_volume->valuedouble : 0,
        
        local_sequence_number->valuedouble,
        p_du_container_information ? p_du_container_information_local_nonprim : NULL,
        m_bs_container_information ? m_bs_container_information_local_nonprim : NULL
    );

    return used_unit_container_local_var;
end:
    if (triggersList) {
        OpenAPI_list_for_each(triggersList, node) {
            OpenAPI_trigger_free(node->data);
        }
        OpenAPI_list_free(triggersList);
        triggersList = NULL;
    }
    if (p_du_container_information_local_nonprim) {
        OpenAPI_pdu_container_information_free(p_du_container_information_local_nonprim);
        p_du_container_information_local_nonprim = NULL;
    }
    if (m_bs_container_information_local_nonprim) {
        OpenAPI_mbs_container_information_free(m_bs_container_information_local_nonprim);
        m_bs_container_information_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_used_unit_container_t *OpenAPI_used_unit_container_copy(OpenAPI_used_unit_container_t *dst, OpenAPI_used_unit_container_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_used_unit_container_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_used_unit_container_convertToJSON() failed");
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

    OpenAPI_used_unit_container_free(dst);
    dst = OpenAPI_used_unit_container_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

