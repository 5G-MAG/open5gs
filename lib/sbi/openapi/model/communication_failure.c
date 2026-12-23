
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "communication_failure.h"

OpenAPI_communication_failure_t *OpenAPI_communication_failure_create(
    char *nas_release_code,
    OpenAPI_ng_ap_cause_t *ran_release_code
)
{
    OpenAPI_communication_failure_t *communication_failure_local_var = ogs_malloc(sizeof(OpenAPI_communication_failure_t));
    ogs_assert(communication_failure_local_var);

    communication_failure_local_var->nas_release_code = nas_release_code;
    communication_failure_local_var->ran_release_code = ran_release_code;

    return communication_failure_local_var;
}

void OpenAPI_communication_failure_free(OpenAPI_communication_failure_t *communication_failure)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == communication_failure) {
        return;
    }
    if (communication_failure->nas_release_code) {
        ogs_free(communication_failure->nas_release_code);
        communication_failure->nas_release_code = NULL;
    }
    if (communication_failure->ran_release_code) {
        OpenAPI_ng_ap_cause_free(communication_failure->ran_release_code);
        communication_failure->ran_release_code = NULL;
    }
    ogs_free(communication_failure);
}

cJSON *OpenAPI_communication_failure_convertToJSON(OpenAPI_communication_failure_t *communication_failure)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (communication_failure == NULL) {
        ogs_error("OpenAPI_communication_failure_convertToJSON() failed [CommunicationFailure]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (communication_failure->nas_release_code) {
    if (cJSON_AddStringToObject(item, "nasReleaseCode", communication_failure->nas_release_code) == NULL) {
        ogs_error("OpenAPI_communication_failure_convertToJSON() failed [nas_release_code]");
        goto end;
    }
    }

    if (communication_failure->ran_release_code) {
    cJSON *ran_release_code_local_JSON = OpenAPI_ng_ap_cause_convertToJSON(communication_failure->ran_release_code);
    if (ran_release_code_local_JSON == NULL) {
        ogs_error("OpenAPI_communication_failure_convertToJSON() failed [ran_release_code]");
        goto end;
    }
    cJSON_AddItemToObject(item, "ranReleaseCode", ran_release_code_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_communication_failure_convertToJSON() failed [ran_release_code]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_communication_failure_t *OpenAPI_communication_failure_parseFromJSON(cJSON *communication_failureJSON)
{
    OpenAPI_communication_failure_t *communication_failure_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *nas_release_code = NULL;
    cJSON *ran_release_code = NULL;
    OpenAPI_ng_ap_cause_t *ran_release_code_local_nonprim = NULL;
    nas_release_code = cJSON_GetObjectItemCaseSensitive(communication_failureJSON, "nasReleaseCode");
    if (nas_release_code) {
    if (!cJSON_IsString(nas_release_code) && !cJSON_IsNull(nas_release_code)) {
        ogs_error("OpenAPI_communication_failure_parseFromJSON() failed [nas_release_code]");
        goto end;
    }
    }

    ran_release_code = cJSON_GetObjectItemCaseSensitive(communication_failureJSON, "ranReleaseCode");
    if (ran_release_code) {
    ran_release_code_local_nonprim = OpenAPI_ng_ap_cause_parseFromJSON(ran_release_code);
    if (!ran_release_code_local_nonprim) {
        ogs_error("OpenAPI_ng_ap_cause_parseFromJSON failed [ran_release_code]");
        goto end;
    }
    }

    communication_failure_local_var = OpenAPI_communication_failure_create (
        nas_release_code && !cJSON_IsNull(nas_release_code) ? ogs_strdup(nas_release_code->valuestring) : NULL,
        ran_release_code ? ran_release_code_local_nonprim : NULL
    );

    return communication_failure_local_var;
end:
    if (ran_release_code_local_nonprim) {
        OpenAPI_ng_ap_cause_free(ran_release_code_local_nonprim);
        ran_release_code_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_communication_failure_t *OpenAPI_communication_failure_copy(OpenAPI_communication_failure_t *dst, OpenAPI_communication_failure_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_communication_failure_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_communication_failure_convertToJSON() failed");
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

    OpenAPI_communication_failure_free(dst);
    dst = OpenAPI_communication_failure_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

