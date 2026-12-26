
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "ue_related_info.h"

OpenAPI_ue_related_info_t *OpenAPI_ue_related_info_create(
    char *supi,
    char *gpsi,
    char *pei,
    OpenAPI_list_t *ue_signalling_info_list,
    OpenAPI_list_t *ue_state_info_list,
    OpenAPI_list_t *timer_info_list
)
{
    OpenAPI_ue_related_info_t *ue_related_info_local_var = ogs_malloc(sizeof(OpenAPI_ue_related_info_t));
    ogs_assert(ue_related_info_local_var);

    ue_related_info_local_var->supi = supi;
    ue_related_info_local_var->gpsi = gpsi;
    ue_related_info_local_var->pei = pei;
    ue_related_info_local_var->ue_signalling_info_list = ue_signalling_info_list;
    ue_related_info_local_var->ue_state_info_list = ue_state_info_list;
    ue_related_info_local_var->timer_info_list = timer_info_list;

    return ue_related_info_local_var;
}

void OpenAPI_ue_related_info_free(OpenAPI_ue_related_info_t *ue_related_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == ue_related_info) {
        return;
    }
    if (ue_related_info->supi) {
        ogs_free(ue_related_info->supi);
        ue_related_info->supi = NULL;
    }
    if (ue_related_info->gpsi) {
        ogs_free(ue_related_info->gpsi);
        ue_related_info->gpsi = NULL;
    }
    if (ue_related_info->pei) {
        ogs_free(ue_related_info->pei);
        ue_related_info->pei = NULL;
    }
    if (ue_related_info->ue_signalling_info_list) {
        OpenAPI_list_for_each(ue_related_info->ue_signalling_info_list, node) {
            OpenAPI_ue_signalling_info_free(node->data);
        }
        OpenAPI_list_free(ue_related_info->ue_signalling_info_list);
        ue_related_info->ue_signalling_info_list = NULL;
    }
    if (ue_related_info->ue_state_info_list) {
        OpenAPI_list_for_each(ue_related_info->ue_state_info_list, node) {
            OpenAPI_ue_state_info_free(node->data);
        }
        OpenAPI_list_free(ue_related_info->ue_state_info_list);
        ue_related_info->ue_state_info_list = NULL;
    }
    if (ue_related_info->timer_info_list) {
        OpenAPI_list_for_each(ue_related_info->timer_info_list, node) {
            OpenAPI_amf_timer_info_free(node->data);
        }
        OpenAPI_list_free(ue_related_info->timer_info_list);
        ue_related_info->timer_info_list = NULL;
    }
    ogs_free(ue_related_info);
}

cJSON *OpenAPI_ue_related_info_convertToJSON(OpenAPI_ue_related_info_t *ue_related_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (ue_related_info == NULL) {
        ogs_error("OpenAPI_ue_related_info_convertToJSON() failed [UeRelatedInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (ue_related_info->supi) {
    if (cJSON_AddStringToObject(item, "supi", ue_related_info->supi) == NULL) {
        ogs_error("OpenAPI_ue_related_info_convertToJSON() failed [supi]");
        goto end;
    }
    }

    if (ue_related_info->gpsi) {
    if (cJSON_AddStringToObject(item, "gpsi", ue_related_info->gpsi) == NULL) {
        ogs_error("OpenAPI_ue_related_info_convertToJSON() failed [gpsi]");
        goto end;
    }
    }

    if (ue_related_info->pei) {
    if (cJSON_AddStringToObject(item, "pei", ue_related_info->pei) == NULL) {
        ogs_error("OpenAPI_ue_related_info_convertToJSON() failed [pei]");
        goto end;
    }
    }

    if (ue_related_info->ue_signalling_info_list) {
    cJSON *ue_signalling_info_listList = cJSON_AddArrayToObject(item, "ueSignallingInfoList");
    if (ue_signalling_info_listList == NULL) {
        ogs_error("OpenAPI_ue_related_info_convertToJSON() failed [ue_signalling_info_list]");
        goto end;
    }
    OpenAPI_list_for_each(ue_related_info->ue_signalling_info_list, node) {
        cJSON *itemLocal = OpenAPI_ue_signalling_info_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_ue_related_info_convertToJSON() failed [ue_signalling_info_list]");
            goto end;
        }
        cJSON_AddItemToArray(ue_signalling_info_listList, itemLocal);
    }
    }

    if (ue_related_info->ue_state_info_list) {
    cJSON *ue_state_info_listList = cJSON_AddArrayToObject(item, "ueStateInfoList");
    if (ue_state_info_listList == NULL) {
        ogs_error("OpenAPI_ue_related_info_convertToJSON() failed [ue_state_info_list]");
        goto end;
    }
    OpenAPI_list_for_each(ue_related_info->ue_state_info_list, node) {
        cJSON *itemLocal = OpenAPI_ue_state_info_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_ue_related_info_convertToJSON() failed [ue_state_info_list]");
            goto end;
        }
        cJSON_AddItemToArray(ue_state_info_listList, itemLocal);
    }
    }

    if (ue_related_info->timer_info_list) {
    cJSON *timer_info_listList = cJSON_AddArrayToObject(item, "timerInfoList");
    if (timer_info_listList == NULL) {
        ogs_error("OpenAPI_ue_related_info_convertToJSON() failed [timer_info_list]");
        goto end;
    }
    OpenAPI_list_for_each(ue_related_info->timer_info_list, node) {
        cJSON *itemLocal = OpenAPI_amf_timer_info_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_ue_related_info_convertToJSON() failed [timer_info_list]");
            goto end;
        }
        cJSON_AddItemToArray(timer_info_listList, itemLocal);
    }
    }

end:
    return item;
}

OpenAPI_ue_related_info_t *OpenAPI_ue_related_info_parseFromJSON(cJSON *ue_related_infoJSON)
{
    OpenAPI_ue_related_info_t *ue_related_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *supi = NULL;
    cJSON *gpsi = NULL;
    cJSON *pei = NULL;
    cJSON *ue_signalling_info_list = NULL;
    OpenAPI_list_t *ue_signalling_info_listList = NULL;
    cJSON *ue_state_info_list = NULL;
    OpenAPI_list_t *ue_state_info_listList = NULL;
    cJSON *timer_info_list = NULL;
    OpenAPI_list_t *timer_info_listList = NULL;
    supi = cJSON_GetObjectItemCaseSensitive(ue_related_infoJSON, "supi");
    if (supi) {
    if (!cJSON_IsString(supi) && !cJSON_IsNull(supi)) {
        ogs_error("OpenAPI_ue_related_info_parseFromJSON() failed [supi]");
        goto end;
    }
    }

    gpsi = cJSON_GetObjectItemCaseSensitive(ue_related_infoJSON, "gpsi");
    if (gpsi) {
    if (!cJSON_IsString(gpsi) && !cJSON_IsNull(gpsi)) {
        ogs_error("OpenAPI_ue_related_info_parseFromJSON() failed [gpsi]");
        goto end;
    }
    }

    pei = cJSON_GetObjectItemCaseSensitive(ue_related_infoJSON, "pei");
    if (pei) {
    if (!cJSON_IsString(pei) && !cJSON_IsNull(pei)) {
        ogs_error("OpenAPI_ue_related_info_parseFromJSON() failed [pei]");
        goto end;
    }
    }

    ue_signalling_info_list = cJSON_GetObjectItemCaseSensitive(ue_related_infoJSON, "ueSignallingInfoList");
    if (ue_signalling_info_list) {
        cJSON *ue_signalling_info_list_local = NULL;
        if (!cJSON_IsArray(ue_signalling_info_list)) {
            ogs_error("OpenAPI_ue_related_info_parseFromJSON() failed [ue_signalling_info_list]");
            goto end;
        }

        ue_signalling_info_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_signalling_info_list_local, ue_signalling_info_list) {
            if (!cJSON_IsObject(ue_signalling_info_list_local)) {
                ogs_error("OpenAPI_ue_related_info_parseFromJSON() failed [ue_signalling_info_list]");
                goto end;
            }
            OpenAPI_ue_signalling_info_t *ue_signalling_info_listItem = OpenAPI_ue_signalling_info_parseFromJSON(ue_signalling_info_list_local);
            if (!ue_signalling_info_listItem) {
                ogs_error("No ue_signalling_info_listItem");
                goto end;
            }
            OpenAPI_list_add(ue_signalling_info_listList, ue_signalling_info_listItem);
        }
    }

    ue_state_info_list = cJSON_GetObjectItemCaseSensitive(ue_related_infoJSON, "ueStateInfoList");
    if (ue_state_info_list) {
        cJSON *ue_state_info_list_local = NULL;
        if (!cJSON_IsArray(ue_state_info_list)) {
            ogs_error("OpenAPI_ue_related_info_parseFromJSON() failed [ue_state_info_list]");
            goto end;
        }

        ue_state_info_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_state_info_list_local, ue_state_info_list) {
            if (!cJSON_IsObject(ue_state_info_list_local)) {
                ogs_error("OpenAPI_ue_related_info_parseFromJSON() failed [ue_state_info_list]");
                goto end;
            }
            OpenAPI_ue_state_info_t *ue_state_info_listItem = OpenAPI_ue_state_info_parseFromJSON(ue_state_info_list_local);
            if (!ue_state_info_listItem) {
                ogs_error("No ue_state_info_listItem");
                goto end;
            }
            OpenAPI_list_add(ue_state_info_listList, ue_state_info_listItem);
        }
    }

    timer_info_list = cJSON_GetObjectItemCaseSensitive(ue_related_infoJSON, "timerInfoList");
    if (timer_info_list) {
        cJSON *timer_info_list_local = NULL;
        if (!cJSON_IsArray(timer_info_list)) {
            ogs_error("OpenAPI_ue_related_info_parseFromJSON() failed [timer_info_list]");
            goto end;
        }

        timer_info_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(timer_info_list_local, timer_info_list) {
            if (!cJSON_IsObject(timer_info_list_local)) {
                ogs_error("OpenAPI_ue_related_info_parseFromJSON() failed [timer_info_list]");
                goto end;
            }
            OpenAPI_amf_timer_info_t *timer_info_listItem = OpenAPI_amf_timer_info_parseFromJSON(timer_info_list_local);
            if (!timer_info_listItem) {
                ogs_error("No timer_info_listItem");
                goto end;
            }
            OpenAPI_list_add(timer_info_listList, timer_info_listItem);
        }
    }

    ue_related_info_local_var = OpenAPI_ue_related_info_create (
        supi && !cJSON_IsNull(supi) ? ogs_strdup(supi->valuestring) : NULL,
        gpsi && !cJSON_IsNull(gpsi) ? ogs_strdup(gpsi->valuestring) : NULL,
        pei && !cJSON_IsNull(pei) ? ogs_strdup(pei->valuestring) : NULL,
        ue_signalling_info_list ? ue_signalling_info_listList : NULL,
        ue_state_info_list ? ue_state_info_listList : NULL,
        timer_info_list ? timer_info_listList : NULL
    );

    return ue_related_info_local_var;
end:
    if (ue_signalling_info_listList) {
        OpenAPI_list_for_each(ue_signalling_info_listList, node) {
            OpenAPI_ue_signalling_info_free(node->data);
        }
        OpenAPI_list_free(ue_signalling_info_listList);
        ue_signalling_info_listList = NULL;
    }
    if (ue_state_info_listList) {
        OpenAPI_list_for_each(ue_state_info_listList, node) {
            OpenAPI_ue_state_info_free(node->data);
        }
        OpenAPI_list_free(ue_state_info_listList);
        ue_state_info_listList = NULL;
    }
    if (timer_info_listList) {
        OpenAPI_list_for_each(timer_info_listList, node) {
            OpenAPI_amf_timer_info_free(node->data);
        }
        OpenAPI_list_free(timer_info_listList);
        timer_info_listList = NULL;
    }
    return NULL;
}

OpenAPI_ue_related_info_t *OpenAPI_ue_related_info_copy(OpenAPI_ue_related_info_t *dst, OpenAPI_ue_related_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_ue_related_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_ue_related_info_convertToJSON() failed");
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

    OpenAPI_ue_related_info_free(dst);
    dst = OpenAPI_ue_related_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

