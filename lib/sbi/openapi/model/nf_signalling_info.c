
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "nf_signalling_info.h"

OpenAPI_nf_signalling_info_t *OpenAPI_nf_signalling_info_create(
    char *nf_instance_id,
    OpenAPI_list_t *nf_sig_info_per_wndw,
    OpenAPI_nf_heartbeat_info_t *nf_heartbeat_info,
    bool is_unexp_status_ind,
    int unexp_status_ind
)
{
    OpenAPI_nf_signalling_info_t *nf_signalling_info_local_var = ogs_malloc(sizeof(OpenAPI_nf_signalling_info_t));
    ogs_assert(nf_signalling_info_local_var);

    nf_signalling_info_local_var->nf_instance_id = nf_instance_id;
    nf_signalling_info_local_var->nf_sig_info_per_wndw = nf_sig_info_per_wndw;
    nf_signalling_info_local_var->nf_heartbeat_info = nf_heartbeat_info;
    nf_signalling_info_local_var->is_unexp_status_ind = is_unexp_status_ind;
    nf_signalling_info_local_var->unexp_status_ind = unexp_status_ind;

    return nf_signalling_info_local_var;
}

void OpenAPI_nf_signalling_info_free(OpenAPI_nf_signalling_info_t *nf_signalling_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == nf_signalling_info) {
        return;
    }
    if (nf_signalling_info->nf_instance_id) {
        ogs_free(nf_signalling_info->nf_instance_id);
        nf_signalling_info->nf_instance_id = NULL;
    }
    if (nf_signalling_info->nf_sig_info_per_wndw) {
        OpenAPI_list_for_each(nf_signalling_info->nf_sig_info_per_wndw, node) {
            OpenAPI_nf_signalling_info_per_time_window_free(node->data);
        }
        OpenAPI_list_free(nf_signalling_info->nf_sig_info_per_wndw);
        nf_signalling_info->nf_sig_info_per_wndw = NULL;
    }
    if (nf_signalling_info->nf_heartbeat_info) {
        OpenAPI_nf_heartbeat_info_free(nf_signalling_info->nf_heartbeat_info);
        nf_signalling_info->nf_heartbeat_info = NULL;
    }
    ogs_free(nf_signalling_info);
}

cJSON *OpenAPI_nf_signalling_info_convertToJSON(OpenAPI_nf_signalling_info_t *nf_signalling_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (nf_signalling_info == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_convertToJSON() failed [NfSignallingInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!nf_signalling_info->nf_instance_id) {
        ogs_error("OpenAPI_nf_signalling_info_convertToJSON() failed [nf_instance_id]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "nfInstanceId", nf_signalling_info->nf_instance_id) == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_convertToJSON() failed [nf_instance_id]");
        goto end;
    }

    if (nf_signalling_info->nf_sig_info_per_wndw) {
    cJSON *nf_sig_info_per_wndwList = cJSON_AddArrayToObject(item, "nfSigInfoPerWndw");
    if (nf_sig_info_per_wndwList == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_convertToJSON() failed [nf_sig_info_per_wndw]");
        goto end;
    }
    OpenAPI_list_for_each(nf_signalling_info->nf_sig_info_per_wndw, node) {
        cJSON *itemLocal = OpenAPI_nf_signalling_info_per_time_window_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_nf_signalling_info_convertToJSON() failed [nf_sig_info_per_wndw]");
            goto end;
        }
        cJSON_AddItemToArray(nf_sig_info_per_wndwList, itemLocal);
    }
    }

    if (nf_signalling_info->nf_heartbeat_info) {
    cJSON *nf_heartbeat_info_local_JSON = OpenAPI_nf_heartbeat_info_convertToJSON(nf_signalling_info->nf_heartbeat_info);
    if (nf_heartbeat_info_local_JSON == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_convertToJSON() failed [nf_heartbeat_info]");
        goto end;
    }
    cJSON_AddItemToObject(item, "nfHeartbeatInfo", nf_heartbeat_info_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_convertToJSON() failed [nf_heartbeat_info]");
        goto end;
    }
    }

    if (nf_signalling_info->is_unexp_status_ind) {
    if (cJSON_AddBoolToObject(item, "unexpStatusInd", nf_signalling_info->unexp_status_ind) == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_convertToJSON() failed [unexp_status_ind]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_nf_signalling_info_t *OpenAPI_nf_signalling_info_parseFromJSON(cJSON *nf_signalling_infoJSON)
{
    OpenAPI_nf_signalling_info_t *nf_signalling_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *nf_instance_id = NULL;
    cJSON *nf_sig_info_per_wndw = NULL;
    OpenAPI_list_t *nf_sig_info_per_wndwList = NULL;
    cJSON *nf_heartbeat_info = NULL;
    OpenAPI_nf_heartbeat_info_t *nf_heartbeat_info_local_nonprim = NULL;
    cJSON *unexp_status_ind = NULL;
    nf_instance_id = cJSON_GetObjectItemCaseSensitive(nf_signalling_infoJSON, "nfInstanceId");
    if (!nf_instance_id) {
        ogs_error("OpenAPI_nf_signalling_info_parseFromJSON() failed [nf_instance_id]");
        goto end;
    }
    if (!cJSON_IsString(nf_instance_id)) {
        ogs_error("OpenAPI_nf_signalling_info_parseFromJSON() failed [nf_instance_id]");
        goto end;
    }

    nf_sig_info_per_wndw = cJSON_GetObjectItemCaseSensitive(nf_signalling_infoJSON, "nfSigInfoPerWndw");
    if (nf_sig_info_per_wndw) {
        cJSON *nf_sig_info_per_wndw_local = NULL;
        if (!cJSON_IsArray(nf_sig_info_per_wndw)) {
            ogs_error("OpenAPI_nf_signalling_info_parseFromJSON() failed [nf_sig_info_per_wndw]");
            goto end;
        }

        nf_sig_info_per_wndwList = OpenAPI_list_create();

        cJSON_ArrayForEach(nf_sig_info_per_wndw_local, nf_sig_info_per_wndw) {
            if (!cJSON_IsObject(nf_sig_info_per_wndw_local)) {
                ogs_error("OpenAPI_nf_signalling_info_parseFromJSON() failed [nf_sig_info_per_wndw]");
                goto end;
            }
            OpenAPI_nf_signalling_info_per_time_window_t *nf_sig_info_per_wndwItem = OpenAPI_nf_signalling_info_per_time_window_parseFromJSON(nf_sig_info_per_wndw_local);
            if (!nf_sig_info_per_wndwItem) {
                ogs_error("No nf_sig_info_per_wndwItem");
                goto end;
            }
            OpenAPI_list_add(nf_sig_info_per_wndwList, nf_sig_info_per_wndwItem);
        }
    }

    nf_heartbeat_info = cJSON_GetObjectItemCaseSensitive(nf_signalling_infoJSON, "nfHeartbeatInfo");
    if (nf_heartbeat_info) {
    nf_heartbeat_info_local_nonprim = OpenAPI_nf_heartbeat_info_parseFromJSON(nf_heartbeat_info);
    if (!nf_heartbeat_info_local_nonprim) {
        ogs_error("OpenAPI_nf_heartbeat_info_parseFromJSON failed [nf_heartbeat_info]");
        goto end;
    }
    }

    unexp_status_ind = cJSON_GetObjectItemCaseSensitive(nf_signalling_infoJSON, "unexpStatusInd");
    if (unexp_status_ind) {
    if (!cJSON_IsBool(unexp_status_ind)) {
        ogs_error("OpenAPI_nf_signalling_info_parseFromJSON() failed [unexp_status_ind]");
        goto end;
    }
    }

    nf_signalling_info_local_var = OpenAPI_nf_signalling_info_create (
        ogs_strdup(nf_instance_id->valuestring),
        nf_sig_info_per_wndw ? nf_sig_info_per_wndwList : NULL,
        nf_heartbeat_info ? nf_heartbeat_info_local_nonprim : NULL,
        unexp_status_ind ? true : false,
        unexp_status_ind ? unexp_status_ind->valueint : 0
    );

    return nf_signalling_info_local_var;
end:
    if (nf_sig_info_per_wndwList) {
        OpenAPI_list_for_each(nf_sig_info_per_wndwList, node) {
            OpenAPI_nf_signalling_info_per_time_window_free(node->data);
        }
        OpenAPI_list_free(nf_sig_info_per_wndwList);
        nf_sig_info_per_wndwList = NULL;
    }
    if (nf_heartbeat_info_local_nonprim) {
        OpenAPI_nf_heartbeat_info_free(nf_heartbeat_info_local_nonprim);
        nf_heartbeat_info_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_nf_signalling_info_t *OpenAPI_nf_signalling_info_copy(OpenAPI_nf_signalling_info_t *dst, OpenAPI_nf_signalling_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_nf_signalling_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_nf_signalling_info_convertToJSON() failed");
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

    OpenAPI_nf_signalling_info_free(dst);
    dst = OpenAPI_nf_signalling_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

