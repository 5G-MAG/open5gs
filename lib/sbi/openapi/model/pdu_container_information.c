
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "pdu_container_information.h"

OpenAPI_pdu_container_information_t *OpenAPI_pdu_container_information_create(
    bool is_m_bs_session_id_null,
    OpenAPI_mbs_session_id_t *m_bs_session_id,
    OpenAPI_mbs_delivery_method_e m_bs_delivery_method
)
{
    OpenAPI_pdu_container_information_t *pdu_container_information_local_var = ogs_malloc(sizeof(OpenAPI_pdu_container_information_t));
    ogs_assert(pdu_container_information_local_var);

    pdu_container_information_local_var->is_m_bs_session_id_null = is_m_bs_session_id_null;
    pdu_container_information_local_var->m_bs_session_id = m_bs_session_id;
    pdu_container_information_local_var->m_bs_delivery_method = m_bs_delivery_method;

    return pdu_container_information_local_var;
}

void OpenAPI_pdu_container_information_free(OpenAPI_pdu_container_information_t *pdu_container_information)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == pdu_container_information) {
        return;
    }
    if (pdu_container_information->m_bs_session_id) {
        OpenAPI_mbs_session_id_free(pdu_container_information->m_bs_session_id);
        pdu_container_information->m_bs_session_id = NULL;
    }
    ogs_free(pdu_container_information);
}

cJSON *OpenAPI_pdu_container_information_convertToJSON(OpenAPI_pdu_container_information_t *pdu_container_information)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (pdu_container_information == NULL) {
        ogs_error("OpenAPI_pdu_container_information_convertToJSON() failed [PDUContainerInformation]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (pdu_container_information->m_bs_session_id) {
    cJSON *m_bs_session_id_local_JSON = OpenAPI_mbs_session_id_convertToJSON(pdu_container_information->m_bs_session_id);
    if (m_bs_session_id_local_JSON == NULL) {
        ogs_error("OpenAPI_pdu_container_information_convertToJSON() failed [m_bs_session_id]");
        goto end;
    }
    cJSON_AddItemToObject(item, "mBSSessionID", m_bs_session_id_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_pdu_container_information_convertToJSON() failed [m_bs_session_id]");
        goto end;
    }
    } else if (pdu_container_information->is_m_bs_session_id_null) {
        if (cJSON_AddNullToObject(item, "mBSSessionID") == NULL) {
            ogs_error("OpenAPI_pdu_container_information_convertToJSON() failed [m_bs_session_id]");
            goto end;
        }
    }

    if (pdu_container_information->m_bs_delivery_method != OpenAPI_mbs_delivery_method_NULL) {
    if (cJSON_AddStringToObject(item, "mBSDeliveryMethod", OpenAPI_mbs_delivery_method_ToString(pdu_container_information->m_bs_delivery_method)) == NULL) {
        ogs_error("OpenAPI_pdu_container_information_convertToJSON() failed [m_bs_delivery_method]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_pdu_container_information_t *OpenAPI_pdu_container_information_parseFromJSON(cJSON *pdu_container_informationJSON)
{
    OpenAPI_pdu_container_information_t *pdu_container_information_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *m_bs_session_id = NULL;
    OpenAPI_mbs_session_id_t *m_bs_session_id_local_nonprim = NULL;
    cJSON *m_bs_delivery_method = NULL;
    OpenAPI_mbs_delivery_method_e m_bs_delivery_methodVariable = 0;
    m_bs_session_id = cJSON_GetObjectItemCaseSensitive(pdu_container_informationJSON, "mBSSessionID");
    if (m_bs_session_id) {
    if (!cJSON_IsNull(m_bs_session_id)) {
    m_bs_session_id_local_nonprim = OpenAPI_mbs_session_id_parseFromJSON(m_bs_session_id);
    if (!m_bs_session_id_local_nonprim) {
        ogs_error("OpenAPI_mbs_session_id_parseFromJSON failed [m_bs_session_id]");
        goto end;
    }
    }
    }

    m_bs_delivery_method = cJSON_GetObjectItemCaseSensitive(pdu_container_informationJSON, "mBSDeliveryMethod");
    if (m_bs_delivery_method) {
    if (!cJSON_IsString(m_bs_delivery_method)) {
        ogs_error("OpenAPI_pdu_container_information_parseFromJSON() failed [m_bs_delivery_method]");
        goto end;
    }
    m_bs_delivery_methodVariable = OpenAPI_mbs_delivery_method_FromString(m_bs_delivery_method->valuestring);
    }

    pdu_container_information_local_var = OpenAPI_pdu_container_information_create (
        m_bs_session_id && cJSON_IsNull(m_bs_session_id) ? true : false,
        m_bs_session_id ? m_bs_session_id_local_nonprim : NULL,
        m_bs_delivery_method ? m_bs_delivery_methodVariable : 0
    );

    return pdu_container_information_local_var;
end:
    if (m_bs_session_id_local_nonprim) {
        OpenAPI_mbs_session_id_free(m_bs_session_id_local_nonprim);
        m_bs_session_id_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_pdu_container_information_t *OpenAPI_pdu_container_information_copy(OpenAPI_pdu_container_information_t *dst, OpenAPI_pdu_container_information_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_pdu_container_information_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_pdu_container_information_convertToJSON() failed");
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

    OpenAPI_pdu_container_information_free(dst);
    dst = OpenAPI_pdu_container_information_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

