
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "nmbsmf_qos_flow_add_modify_request_item.h"

OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *OpenAPI_nmbsmf_qos_flow_add_modify_request_item_create(
    int qfi,
    OpenAPI_nmbsmf_qos_flow_profile_t *qos_flow_profile
)
{
    OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *nmbsmf_qos_flow_add_modify_request_item_local_var = ogs_malloc(sizeof(OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t));
    ogs_assert(nmbsmf_qos_flow_add_modify_request_item_local_var);

    nmbsmf_qos_flow_add_modify_request_item_local_var->qfi = qfi;
    nmbsmf_qos_flow_add_modify_request_item_local_var->qos_flow_profile = qos_flow_profile;

    return nmbsmf_qos_flow_add_modify_request_item_local_var;
}

void OpenAPI_nmbsmf_qos_flow_add_modify_request_item_free(OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *nmbsmf_qos_flow_add_modify_request_item)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == nmbsmf_qos_flow_add_modify_request_item) {
        return;
    }
    if (nmbsmf_qos_flow_add_modify_request_item->qos_flow_profile) {
        OpenAPI_nmbsmf_qos_flow_profile_free(nmbsmf_qos_flow_add_modify_request_item->qos_flow_profile);
        nmbsmf_qos_flow_add_modify_request_item->qos_flow_profile = NULL;
    }
    ogs_free(nmbsmf_qos_flow_add_modify_request_item);
}

cJSON *OpenAPI_nmbsmf_qos_flow_add_modify_request_item_convertToJSON(OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *nmbsmf_qos_flow_add_modify_request_item)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (nmbsmf_qos_flow_add_modify_request_item == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_add_modify_request_item_convertToJSON() failed [NmbsmfQosFlowAddModifyRequestItem]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (cJSON_AddNumberToObject(item, "qfi", nmbsmf_qos_flow_add_modify_request_item->qfi) == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_add_modify_request_item_convertToJSON() failed [qfi]");
        goto end;
    }

    if (nmbsmf_qos_flow_add_modify_request_item->qos_flow_profile) {
    cJSON *qos_flow_profile_local_JSON = OpenAPI_nmbsmf_qos_flow_profile_convertToJSON(nmbsmf_qos_flow_add_modify_request_item->qos_flow_profile);
    if (qos_flow_profile_local_JSON == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_add_modify_request_item_convertToJSON() failed [qos_flow_profile]");
        goto end;
    }
    cJSON_AddItemToObject(item, "qosFlowProfile", qos_flow_profile_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_add_modify_request_item_convertToJSON() failed [qos_flow_profile]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *OpenAPI_nmbsmf_qos_flow_add_modify_request_item_parseFromJSON(cJSON *nmbsmf_qos_flow_add_modify_request_itemJSON)
{
    OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *nmbsmf_qos_flow_add_modify_request_item_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *qfi = NULL;
    cJSON *qos_flow_profile = NULL;
    OpenAPI_nmbsmf_qos_flow_profile_t *qos_flow_profile_local_nonprim = NULL;
    qfi = cJSON_GetObjectItemCaseSensitive(nmbsmf_qos_flow_add_modify_request_itemJSON, "qfi");
    if (!qfi) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_add_modify_request_item_parseFromJSON() failed [qfi]");
        goto end;
    }
    if (!cJSON_IsNumber(qfi)) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_add_modify_request_item_parseFromJSON() failed [qfi]");
        goto end;
    }

    qos_flow_profile = cJSON_GetObjectItemCaseSensitive(nmbsmf_qos_flow_add_modify_request_itemJSON, "qosFlowProfile");
    if (qos_flow_profile) {
    qos_flow_profile_local_nonprim = OpenAPI_nmbsmf_qos_flow_profile_parseFromJSON(qos_flow_profile);
    if (!qos_flow_profile_local_nonprim) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_profile_parseFromJSON failed [qos_flow_profile]");
        goto end;
    }
    }

    nmbsmf_qos_flow_add_modify_request_item_local_var = OpenAPI_nmbsmf_qos_flow_add_modify_request_item_create (
        
        qfi->valuedouble,
        qos_flow_profile ? qos_flow_profile_local_nonprim : NULL
    );

    return nmbsmf_qos_flow_add_modify_request_item_local_var;
end:
    if (qos_flow_profile_local_nonprim) {
        OpenAPI_nmbsmf_qos_flow_profile_free(qos_flow_profile_local_nonprim);
        qos_flow_profile_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *OpenAPI_nmbsmf_qos_flow_add_modify_request_item_copy(OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *dst, OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_nmbsmf_qos_flow_add_modify_request_item_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_nmbsmf_qos_flow_add_modify_request_item_convertToJSON() failed");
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

    OpenAPI_nmbsmf_qos_flow_add_modify_request_item_free(dst);
    dst = OpenAPI_nmbsmf_qos_flow_add_modify_request_item_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

