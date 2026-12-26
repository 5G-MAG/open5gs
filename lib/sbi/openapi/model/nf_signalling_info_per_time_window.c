
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "nf_signalling_info_per_time_window.h"

OpenAPI_nf_signalling_info_per_time_window_t *OpenAPI_nf_signalling_info_per_time_window_create(
    OpenAPI_time_window_t *tw,
    OpenAPI_list_t *nf_sig_info_per_service
)
{
    OpenAPI_nf_signalling_info_per_time_window_t *nf_signalling_info_per_time_window_local_var = ogs_malloc(sizeof(OpenAPI_nf_signalling_info_per_time_window_t));
    ogs_assert(nf_signalling_info_per_time_window_local_var);

    nf_signalling_info_per_time_window_local_var->tw = tw;
    nf_signalling_info_per_time_window_local_var->nf_sig_info_per_service = nf_sig_info_per_service;

    return nf_signalling_info_per_time_window_local_var;
}

void OpenAPI_nf_signalling_info_per_time_window_free(OpenAPI_nf_signalling_info_per_time_window_t *nf_signalling_info_per_time_window)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == nf_signalling_info_per_time_window) {
        return;
    }
    if (nf_signalling_info_per_time_window->tw) {
        OpenAPI_time_window_free(nf_signalling_info_per_time_window->tw);
        nf_signalling_info_per_time_window->tw = NULL;
    }
    if (nf_signalling_info_per_time_window->nf_sig_info_per_service) {
        OpenAPI_list_for_each(nf_signalling_info_per_time_window->nf_sig_info_per_service, node) {
            OpenAPI_nf_signalling_info_per_service_free(node->data);
        }
        OpenAPI_list_free(nf_signalling_info_per_time_window->nf_sig_info_per_service);
        nf_signalling_info_per_time_window->nf_sig_info_per_service = NULL;
    }
    ogs_free(nf_signalling_info_per_time_window);
}

cJSON *OpenAPI_nf_signalling_info_per_time_window_convertToJSON(OpenAPI_nf_signalling_info_per_time_window_t *nf_signalling_info_per_time_window)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (nf_signalling_info_per_time_window == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_time_window_convertToJSON() failed [NfSignallingInfoPerTimeWindow]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!nf_signalling_info_per_time_window->tw) {
        ogs_error("OpenAPI_nf_signalling_info_per_time_window_convertToJSON() failed [tw]");
        return NULL;
    }
    cJSON *tw_local_JSON = OpenAPI_time_window_convertToJSON(nf_signalling_info_per_time_window->tw);
    if (tw_local_JSON == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_time_window_convertToJSON() failed [tw]");
        goto end;
    }
    cJSON_AddItemToObject(item, "tw", tw_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_time_window_convertToJSON() failed [tw]");
        goto end;
    }

    if (!nf_signalling_info_per_time_window->nf_sig_info_per_service) {
        ogs_error("OpenAPI_nf_signalling_info_per_time_window_convertToJSON() failed [nf_sig_info_per_service]");
        return NULL;
    }
    cJSON *nf_sig_info_per_serviceList = cJSON_AddArrayToObject(item, "nfSigInfoPerService");
    if (nf_sig_info_per_serviceList == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_time_window_convertToJSON() failed [nf_sig_info_per_service]");
        goto end;
    }
    OpenAPI_list_for_each(nf_signalling_info_per_time_window->nf_sig_info_per_service, node) {
        cJSON *itemLocal = OpenAPI_nf_signalling_info_per_service_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_nf_signalling_info_per_time_window_convertToJSON() failed [nf_sig_info_per_service]");
            goto end;
        }
        cJSON_AddItemToArray(nf_sig_info_per_serviceList, itemLocal);
    }

end:
    return item;
}

OpenAPI_nf_signalling_info_per_time_window_t *OpenAPI_nf_signalling_info_per_time_window_parseFromJSON(cJSON *nf_signalling_info_per_time_windowJSON)
{
    OpenAPI_nf_signalling_info_per_time_window_t *nf_signalling_info_per_time_window_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *tw = NULL;
    OpenAPI_time_window_t *tw_local_nonprim = NULL;
    cJSON *nf_sig_info_per_service = NULL;
    OpenAPI_list_t *nf_sig_info_per_serviceList = NULL;
    tw = cJSON_GetObjectItemCaseSensitive(nf_signalling_info_per_time_windowJSON, "tw");
    if (!tw) {
        ogs_error("OpenAPI_nf_signalling_info_per_time_window_parseFromJSON() failed [tw]");
        goto end;
    }
    tw_local_nonprim = OpenAPI_time_window_parseFromJSON(tw);
    if (!tw_local_nonprim) {
        ogs_error("OpenAPI_time_window_parseFromJSON failed [tw]");
        goto end;
    }

    nf_sig_info_per_service = cJSON_GetObjectItemCaseSensitive(nf_signalling_info_per_time_windowJSON, "nfSigInfoPerService");
    if (!nf_sig_info_per_service) {
        ogs_error("OpenAPI_nf_signalling_info_per_time_window_parseFromJSON() failed [nf_sig_info_per_service]");
        goto end;
    }
        cJSON *nf_sig_info_per_service_local = NULL;
        if (!cJSON_IsArray(nf_sig_info_per_service)) {
            ogs_error("OpenAPI_nf_signalling_info_per_time_window_parseFromJSON() failed [nf_sig_info_per_service]");
            goto end;
        }

        nf_sig_info_per_serviceList = OpenAPI_list_create();

        cJSON_ArrayForEach(nf_sig_info_per_service_local, nf_sig_info_per_service) {
            if (!cJSON_IsObject(nf_sig_info_per_service_local)) {
                ogs_error("OpenAPI_nf_signalling_info_per_time_window_parseFromJSON() failed [nf_sig_info_per_service]");
                goto end;
            }
            OpenAPI_nf_signalling_info_per_service_t *nf_sig_info_per_serviceItem = OpenAPI_nf_signalling_info_per_service_parseFromJSON(nf_sig_info_per_service_local);
            if (!nf_sig_info_per_serviceItem) {
                ogs_error("No nf_sig_info_per_serviceItem");
                goto end;
            }
            OpenAPI_list_add(nf_sig_info_per_serviceList, nf_sig_info_per_serviceItem);
        }

    nf_signalling_info_per_time_window_local_var = OpenAPI_nf_signalling_info_per_time_window_create (
        tw_local_nonprim,
        nf_sig_info_per_serviceList
    );

    return nf_signalling_info_per_time_window_local_var;
end:
    if (tw_local_nonprim) {
        OpenAPI_time_window_free(tw_local_nonprim);
        tw_local_nonprim = NULL;
    }
    if (nf_sig_info_per_serviceList) {
        OpenAPI_list_for_each(nf_sig_info_per_serviceList, node) {
            OpenAPI_nf_signalling_info_per_service_free(node->data);
        }
        OpenAPI_list_free(nf_sig_info_per_serviceList);
        nf_sig_info_per_serviceList = NULL;
    }
    return NULL;
}

OpenAPI_nf_signalling_info_per_time_window_t *OpenAPI_nf_signalling_info_per_time_window_copy(OpenAPI_nf_signalling_info_per_time_window_t *dst, OpenAPI_nf_signalling_info_per_time_window_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_nf_signalling_info_per_time_window_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_nf_signalling_info_per_time_window_convertToJSON() failed");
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

    OpenAPI_nf_signalling_info_per_time_window_free(dst);
    dst = OpenAPI_nf_signalling_info_per_time_window_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

