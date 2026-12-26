
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "pdu_session_charging_information.h"

OpenAPI_pdu_session_charging_information_t *OpenAPI_pdu_session_charging_information_create(
    bool is_charging_id,
    int charging_id,
    OpenAPI_user_information_t *user_information,
    OpenAPI_pdu_session_information_t *pdu_session_information
)
{
    OpenAPI_pdu_session_charging_information_t *pdu_session_charging_information_local_var = ogs_malloc(sizeof(OpenAPI_pdu_session_charging_information_t));
    ogs_assert(pdu_session_charging_information_local_var);

    pdu_session_charging_information_local_var->is_charging_id = is_charging_id;
    pdu_session_charging_information_local_var->charging_id = charging_id;
    pdu_session_charging_information_local_var->user_information = user_information;
    pdu_session_charging_information_local_var->pdu_session_information = pdu_session_information;

    return pdu_session_charging_information_local_var;
}

void OpenAPI_pdu_session_charging_information_free(OpenAPI_pdu_session_charging_information_t *pdu_session_charging_information)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == pdu_session_charging_information) {
        return;
    }
    if (pdu_session_charging_information->user_information) {
        OpenAPI_user_information_free(pdu_session_charging_information->user_information);
        pdu_session_charging_information->user_information = NULL;
    }
    if (pdu_session_charging_information->pdu_session_information) {
        OpenAPI_pdu_session_information_free(pdu_session_charging_information->pdu_session_information);
        pdu_session_charging_information->pdu_session_information = NULL;
    }
    ogs_free(pdu_session_charging_information);
}

cJSON *OpenAPI_pdu_session_charging_information_convertToJSON(OpenAPI_pdu_session_charging_information_t *pdu_session_charging_information)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (pdu_session_charging_information == NULL) {
        ogs_error("OpenAPI_pdu_session_charging_information_convertToJSON() failed [PDUSessionChargingInformation]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (pdu_session_charging_information->is_charging_id) {
    if (cJSON_AddNumberToObject(item, "chargingId", pdu_session_charging_information->charging_id) == NULL) {
        ogs_error("OpenAPI_pdu_session_charging_information_convertToJSON() failed [charging_id]");
        goto end;
    }
    }

    if (pdu_session_charging_information->user_information) {
    cJSON *user_information_local_JSON = OpenAPI_user_information_convertToJSON(pdu_session_charging_information->user_information);
    if (user_information_local_JSON == NULL) {
        ogs_error("OpenAPI_pdu_session_charging_information_convertToJSON() failed [user_information]");
        goto end;
    }
    cJSON_AddItemToObject(item, "userInformation", user_information_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_pdu_session_charging_information_convertToJSON() failed [user_information]");
        goto end;
    }
    }

    if (pdu_session_charging_information->pdu_session_information) {
    cJSON *pdu_session_information_local_JSON = OpenAPI_pdu_session_information_convertToJSON(pdu_session_charging_information->pdu_session_information);
    if (pdu_session_information_local_JSON == NULL) {
        ogs_error("OpenAPI_pdu_session_charging_information_convertToJSON() failed [pdu_session_information]");
        goto end;
    }
    cJSON_AddItemToObject(item, "pduSessionInformation", pdu_session_information_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_pdu_session_charging_information_convertToJSON() failed [pdu_session_information]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_pdu_session_charging_information_t *OpenAPI_pdu_session_charging_information_parseFromJSON(cJSON *pdu_session_charging_informationJSON)
{
    OpenAPI_pdu_session_charging_information_t *pdu_session_charging_information_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *charging_id = NULL;
    cJSON *user_information = NULL;
    OpenAPI_user_information_t *user_information_local_nonprim = NULL;
    cJSON *pdu_session_information = NULL;
    OpenAPI_pdu_session_information_t *pdu_session_information_local_nonprim = NULL;
    charging_id = cJSON_GetObjectItemCaseSensitive(pdu_session_charging_informationJSON, "chargingId");
    if (charging_id) {
    if (!cJSON_IsNumber(charging_id)) {
        ogs_error("OpenAPI_pdu_session_charging_information_parseFromJSON() failed [charging_id]");
        goto end;
    }
    }

    user_information = cJSON_GetObjectItemCaseSensitive(pdu_session_charging_informationJSON, "userInformation");
    if (user_information) {
    user_information_local_nonprim = OpenAPI_user_information_parseFromJSON(user_information);
    if (!user_information_local_nonprim) {
        ogs_error("OpenAPI_user_information_parseFromJSON failed [user_information]");
        goto end;
    }
    }

    pdu_session_information = cJSON_GetObjectItemCaseSensitive(pdu_session_charging_informationJSON, "pduSessionInformation");
    if (pdu_session_information) {
    pdu_session_information_local_nonprim = OpenAPI_pdu_session_information_parseFromJSON(pdu_session_information);
    if (!pdu_session_information_local_nonprim) {
        ogs_error("OpenAPI_pdu_session_information_parseFromJSON failed [pdu_session_information]");
        goto end;
    }
    }

    pdu_session_charging_information_local_var = OpenAPI_pdu_session_charging_information_create (
        charging_id ? true : false,
        charging_id ? charging_id->valuedouble : 0,
        user_information ? user_information_local_nonprim : NULL,
        pdu_session_information ? pdu_session_information_local_nonprim : NULL
    );

    return pdu_session_charging_information_local_var;
end:
    if (user_information_local_nonprim) {
        OpenAPI_user_information_free(user_information_local_nonprim);
        user_information_local_nonprim = NULL;
    }
    if (pdu_session_information_local_nonprim) {
        OpenAPI_pdu_session_information_free(pdu_session_information_local_nonprim);
        pdu_session_information_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_pdu_session_charging_information_t *OpenAPI_pdu_session_charging_information_copy(OpenAPI_pdu_session_charging_information_t *dst, OpenAPI_pdu_session_charging_information_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_pdu_session_charging_information_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_pdu_session_charging_information_convertToJSON() failed");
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

    OpenAPI_pdu_session_charging_information_free(dst);
    dst = OpenAPI_pdu_session_charging_information_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

