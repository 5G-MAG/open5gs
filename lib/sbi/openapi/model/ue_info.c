
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "ue_info.h"

OpenAPI_ue_info_t *OpenAPI_ue_info_create(
    OpenAPI_list_t *ue_list,
    bool is_pdu_session_id,
    int pdu_session_id
)
{
    OpenAPI_ue_info_t *ue_info_local_var = ogs_malloc(sizeof(OpenAPI_ue_info_t));
    ogs_assert(ue_info_local_var);

    ue_info_local_var->ue_list = ue_list;
    ue_info_local_var->is_pdu_session_id = is_pdu_session_id;
    ue_info_local_var->pdu_session_id = pdu_session_id;

    return ue_info_local_var;
}

void OpenAPI_ue_info_free(OpenAPI_ue_info_t *ue_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == ue_info) {
        return;
    }
    if (ue_info->ue_list) {
        OpenAPI_list_for_each(ue_info->ue_list, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(ue_info->ue_list);
        ue_info->ue_list = NULL;
    }
    ogs_free(ue_info);
}

cJSON *OpenAPI_ue_info_convertToJSON(OpenAPI_ue_info_t *ue_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (ue_info == NULL) {
        ogs_error("OpenAPI_ue_info_convertToJSON() failed [UeInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!ue_info->ue_list) {
        ogs_error("OpenAPI_ue_info_convertToJSON() failed [ue_list]");
        return NULL;
    }
    cJSON *ue_listList = cJSON_AddArrayToObject(item, "ueList");
    if (ue_listList == NULL) {
        ogs_error("OpenAPI_ue_info_convertToJSON() failed [ue_list]");
        goto end;
    }
    OpenAPI_list_for_each(ue_info->ue_list, node) {
        if (cJSON_AddStringToObject(ue_listList, "", (char*)node->data) == NULL) {
            ogs_error("OpenAPI_ue_info_convertToJSON() failed [ue_list]");
            goto end;
        }
    }

    if (ue_info->is_pdu_session_id) {
    if (cJSON_AddNumberToObject(item, "pduSessionId", ue_info->pdu_session_id) == NULL) {
        ogs_error("OpenAPI_ue_info_convertToJSON() failed [pdu_session_id]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_ue_info_t *OpenAPI_ue_info_parseFromJSON(cJSON *ue_infoJSON)
{
    OpenAPI_ue_info_t *ue_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *ue_list = NULL;
    OpenAPI_list_t *ue_listList = NULL;
    cJSON *pdu_session_id = NULL;
    ue_list = cJSON_GetObjectItemCaseSensitive(ue_infoJSON, "ueList");
    if (!ue_list) {
        ogs_error("OpenAPI_ue_info_parseFromJSON() failed [ue_list]");
        goto end;
    }
        cJSON *ue_list_local = NULL;
        if (!cJSON_IsArray(ue_list)) {
            ogs_error("OpenAPI_ue_info_parseFromJSON() failed [ue_list]");
            goto end;
        }

        ue_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_list_local, ue_list) {
            double *localDouble = NULL;
            int *localInt = NULL;
            if (!cJSON_IsString(ue_list_local)) {
                ogs_error("OpenAPI_ue_info_parseFromJSON() failed [ue_list]");
                goto end;
            }
            OpenAPI_list_add(ue_listList, ogs_strdup(ue_list_local->valuestring));
        }

    pdu_session_id = cJSON_GetObjectItemCaseSensitive(ue_infoJSON, "pduSessionId");
    if (pdu_session_id) {
    if (!cJSON_IsNumber(pdu_session_id)) {
        ogs_error("OpenAPI_ue_info_parseFromJSON() failed [pdu_session_id]");
        goto end;
    }
    }

    ue_info_local_var = OpenAPI_ue_info_create (
        ue_listList,
        pdu_session_id ? true : false,
        pdu_session_id ? pdu_session_id->valuedouble : 0
    );

    return ue_info_local_var;
end:
    if (ue_listList) {
        OpenAPI_list_for_each(ue_listList, node) {
            ogs_free(node->data);
        }
        OpenAPI_list_free(ue_listList);
        ue_listList = NULL;
    }
    return NULL;
}

OpenAPI_ue_info_t *OpenAPI_ue_info_copy(OpenAPI_ue_info_t *dst, OpenAPI_ue_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_ue_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_ue_info_convertToJSON() failed");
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

    OpenAPI_ue_info_free(dst);
    dst = OpenAPI_ue_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

