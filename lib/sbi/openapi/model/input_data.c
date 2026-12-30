
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "input_data.h"

OpenAPI_input_data_t *OpenAPI_input_data_create(
    char *amf_id,
    char *supi,
    OpenAPI_ncgi_t *ncgi,
    OpenAPI_mbsr_info_t *mbsr_info,
    OpenAPI_additional_ue_info_t *additional_ue_info,
    char *supported_features
)
{
    OpenAPI_input_data_t *input_data_local_var = ogs_malloc(sizeof(OpenAPI_input_data_t));
    ogs_assert(input_data_local_var);

    input_data_local_var->amf_id = amf_id;
    input_data_local_var->supi = supi;
    input_data_local_var->ncgi = ncgi;
    input_data_local_var->mbsr_info = mbsr_info;
    input_data_local_var->additional_ue_info = additional_ue_info;
    input_data_local_var->supported_features = supported_features;

    return input_data_local_var;
}

void OpenAPI_input_data_free(OpenAPI_input_data_t *input_data)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == input_data) {
        return;
    }
    if (input_data->amf_id) {
        ogs_free(input_data->amf_id);
        input_data->amf_id = NULL;
    }
    if (input_data->supi) {
        ogs_free(input_data->supi);
        input_data->supi = NULL;
    }
    if (input_data->ncgi) {
        OpenAPI_ncgi_free(input_data->ncgi);
        input_data->ncgi = NULL;
    }
    if (input_data->mbsr_info) {
        OpenAPI_mbsr_info_free(input_data->mbsr_info);
        input_data->mbsr_info = NULL;
    }
    if (input_data->additional_ue_info) {
        OpenAPI_additional_ue_info_free(input_data->additional_ue_info);
        input_data->additional_ue_info = NULL;
    }
    if (input_data->supported_features) {
        ogs_free(input_data->supported_features);
        input_data->supported_features = NULL;
    }
    ogs_free(input_data);
}

cJSON *OpenAPI_input_data_convertToJSON(OpenAPI_input_data_t *input_data)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (input_data == NULL) {
        ogs_error("OpenAPI_input_data_convertToJSON() failed [InputData]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (input_data->amf_id) {
    if (cJSON_AddStringToObject(item, "amfId", input_data->amf_id) == NULL) {
        ogs_error("OpenAPI_input_data_convertToJSON() failed [amf_id]");
        goto end;
    }
    }

    if (input_data->supi) {
    if (cJSON_AddStringToObject(item, "supi", input_data->supi) == NULL) {
        ogs_error("OpenAPI_input_data_convertToJSON() failed [supi]");
        goto end;
    }
    }

    if (input_data->ncgi) {
    cJSON *ncgi_local_JSON = OpenAPI_ncgi_convertToJSON(input_data->ncgi);
    if (ncgi_local_JSON == NULL) {
        ogs_error("OpenAPI_input_data_convertToJSON() failed [ncgi]");
        goto end;
    }
    cJSON_AddItemToObject(item, "ncgi", ncgi_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_input_data_convertToJSON() failed [ncgi]");
        goto end;
    }
    }

    if (input_data->mbsr_info) {
    cJSON *mbsr_info_local_JSON = OpenAPI_mbsr_info_convertToJSON(input_data->mbsr_info);
    if (mbsr_info_local_JSON == NULL) {
        ogs_error("OpenAPI_input_data_convertToJSON() failed [mbsr_info]");
        goto end;
    }
    cJSON_AddItemToObject(item, "mbsrInfo", mbsr_info_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_input_data_convertToJSON() failed [mbsr_info]");
        goto end;
    }
    }

    if (input_data->additional_ue_info) {
    cJSON *additional_ue_info_local_JSON = OpenAPI_additional_ue_info_convertToJSON(input_data->additional_ue_info);
    if (additional_ue_info_local_JSON == NULL) {
        ogs_error("OpenAPI_input_data_convertToJSON() failed [additional_ue_info]");
        goto end;
    }
    cJSON_AddItemToObject(item, "additionalUeInfo", additional_ue_info_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_input_data_convertToJSON() failed [additional_ue_info]");
        goto end;
    }
    }

    if (input_data->supported_features) {
    if (cJSON_AddStringToObject(item, "supportedFeatures", input_data->supported_features) == NULL) {
        ogs_error("OpenAPI_input_data_convertToJSON() failed [supported_features]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_input_data_t *OpenAPI_input_data_parseFromJSON(cJSON *input_dataJSON)
{
    OpenAPI_input_data_t *input_data_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *amf_id = NULL;
    cJSON *supi = NULL;
    cJSON *ncgi = NULL;
    OpenAPI_ncgi_t *ncgi_local_nonprim = NULL;
    cJSON *mbsr_info = NULL;
    OpenAPI_mbsr_info_t *mbsr_info_local_nonprim = NULL;
    cJSON *additional_ue_info = NULL;
    OpenAPI_additional_ue_info_t *additional_ue_info_local_nonprim = NULL;
    cJSON *supported_features = NULL;
    amf_id = cJSON_GetObjectItemCaseSensitive(input_dataJSON, "amfId");
    if (amf_id) {
    if (!cJSON_IsString(amf_id) && !cJSON_IsNull(amf_id)) {
        ogs_error("OpenAPI_input_data_parseFromJSON() failed [amf_id]");
        goto end;
    }
    }

    supi = cJSON_GetObjectItemCaseSensitive(input_dataJSON, "supi");
    if (supi) {
    if (!cJSON_IsString(supi) && !cJSON_IsNull(supi)) {
        ogs_error("OpenAPI_input_data_parseFromJSON() failed [supi]");
        goto end;
    }
    }

    ncgi = cJSON_GetObjectItemCaseSensitive(input_dataJSON, "ncgi");
    if (ncgi) {
    ncgi_local_nonprim = OpenAPI_ncgi_parseFromJSON(ncgi);
    if (!ncgi_local_nonprim) {
        ogs_error("OpenAPI_ncgi_parseFromJSON failed [ncgi]");
        goto end;
    }
    }

    mbsr_info = cJSON_GetObjectItemCaseSensitive(input_dataJSON, "mbsrInfo");
    if (mbsr_info) {
    mbsr_info_local_nonprim = OpenAPI_mbsr_info_parseFromJSON(mbsr_info);
    if (!mbsr_info_local_nonprim) {
        ogs_error("OpenAPI_mbsr_info_parseFromJSON failed [mbsr_info]");
        goto end;
    }
    }

    additional_ue_info = cJSON_GetObjectItemCaseSensitive(input_dataJSON, "additionalUeInfo");
    if (additional_ue_info) {
    additional_ue_info_local_nonprim = OpenAPI_additional_ue_info_parseFromJSON(additional_ue_info);
    if (!additional_ue_info_local_nonprim) {
        ogs_error("OpenAPI_additional_ue_info_parseFromJSON failed [additional_ue_info]");
        goto end;
    }
    }

    supported_features = cJSON_GetObjectItemCaseSensitive(input_dataJSON, "supportedFeatures");
    if (supported_features) {
    if (!cJSON_IsString(supported_features) && !cJSON_IsNull(supported_features)) {
        ogs_error("OpenAPI_input_data_parseFromJSON() failed [supported_features]");
        goto end;
    }
    }

    input_data_local_var = OpenAPI_input_data_create (
        amf_id && !cJSON_IsNull(amf_id) ? ogs_strdup(amf_id->valuestring) : NULL,
        supi && !cJSON_IsNull(supi) ? ogs_strdup(supi->valuestring) : NULL,
        ncgi ? ncgi_local_nonprim : NULL,
        mbsr_info ? mbsr_info_local_nonprim : NULL,
        additional_ue_info ? additional_ue_info_local_nonprim : NULL,
        supported_features && !cJSON_IsNull(supported_features) ? ogs_strdup(supported_features->valuestring) : NULL
    );

    return input_data_local_var;
end:
    if (ncgi_local_nonprim) {
        OpenAPI_ncgi_free(ncgi_local_nonprim);
        ncgi_local_nonprim = NULL;
    }
    if (mbsr_info_local_nonprim) {
        OpenAPI_mbsr_info_free(mbsr_info_local_nonprim);
        mbsr_info_local_nonprim = NULL;
    }
    if (additional_ue_info_local_nonprim) {
        OpenAPI_additional_ue_info_free(additional_ue_info_local_nonprim);
        additional_ue_info_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_input_data_t *OpenAPI_input_data_copy(OpenAPI_input_data_t *dst, OpenAPI_input_data_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_input_data_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_input_data_convertToJSON() failed");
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

    OpenAPI_input_data_free(dst);
    dst = OpenAPI_input_data_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

