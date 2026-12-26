
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "signalling_measurement_info.h"

OpenAPI_signalling_measurement_info_t *OpenAPI_signalling_measurement_info_create(
    OpenAPI_nf_signalling_info_t *nf_signalling_info
)
{
    OpenAPI_signalling_measurement_info_t *signalling_measurement_info_local_var = ogs_malloc(sizeof(OpenAPI_signalling_measurement_info_t));
    ogs_assert(signalling_measurement_info_local_var);

    signalling_measurement_info_local_var->nf_signalling_info = nf_signalling_info;

    return signalling_measurement_info_local_var;
}

void OpenAPI_signalling_measurement_info_free(OpenAPI_signalling_measurement_info_t *signalling_measurement_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == signalling_measurement_info) {
        return;
    }
    if (signalling_measurement_info->nf_signalling_info) {
        OpenAPI_nf_signalling_info_free(signalling_measurement_info->nf_signalling_info);
        signalling_measurement_info->nf_signalling_info = NULL;
    }
    ogs_free(signalling_measurement_info);
}

cJSON *OpenAPI_signalling_measurement_info_convertToJSON(OpenAPI_signalling_measurement_info_t *signalling_measurement_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (signalling_measurement_info == NULL) {
        ogs_error("OpenAPI_signalling_measurement_info_convertToJSON() failed [SignallingMeasurementInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (signalling_measurement_info->nf_signalling_info) {
    cJSON *nf_signalling_info_local_JSON = OpenAPI_nf_signalling_info_convertToJSON(signalling_measurement_info->nf_signalling_info);
    if (nf_signalling_info_local_JSON == NULL) {
        ogs_error("OpenAPI_signalling_measurement_info_convertToJSON() failed [nf_signalling_info]");
        goto end;
    }
    cJSON_AddItemToObject(item, "nfSignallingInfo", nf_signalling_info_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_signalling_measurement_info_convertToJSON() failed [nf_signalling_info]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_signalling_measurement_info_t *OpenAPI_signalling_measurement_info_parseFromJSON(cJSON *signalling_measurement_infoJSON)
{
    OpenAPI_signalling_measurement_info_t *signalling_measurement_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *nf_signalling_info = NULL;
    OpenAPI_nf_signalling_info_t *nf_signalling_info_local_nonprim = NULL;
    nf_signalling_info = cJSON_GetObjectItemCaseSensitive(signalling_measurement_infoJSON, "nfSignallingInfo");
    if (nf_signalling_info) {
    nf_signalling_info_local_nonprim = OpenAPI_nf_signalling_info_parseFromJSON(nf_signalling_info);
    if (!nf_signalling_info_local_nonprim) {
        ogs_error("OpenAPI_nf_signalling_info_parseFromJSON failed [nf_signalling_info]");
        goto end;
    }
    }

    signalling_measurement_info_local_var = OpenAPI_signalling_measurement_info_create (
        nf_signalling_info ? nf_signalling_info_local_nonprim : NULL
    );

    return signalling_measurement_info_local_var;
end:
    if (nf_signalling_info_local_nonprim) {
        OpenAPI_nf_signalling_info_free(nf_signalling_info_local_nonprim);
        nf_signalling_info_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_signalling_measurement_info_t *OpenAPI_signalling_measurement_info_copy(OpenAPI_signalling_measurement_info_t *dst, OpenAPI_signalling_measurement_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_signalling_measurement_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_signalling_measurement_info_convertToJSON() failed");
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

    OpenAPI_signalling_measurement_info_free(dst);
    dst = OpenAPI_signalling_measurement_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

