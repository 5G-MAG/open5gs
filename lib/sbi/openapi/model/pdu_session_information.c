
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "pdu_session_information.h"

OpenAPI_pdu_session_information_t *OpenAPI_pdu_session_information_create(
    OpenAPI_network_slicing_info_t *network_slicing_info,
    int pdu_session_id,
    OpenAPI_pdu_session_type_e pdu_type,
    OpenAPI_ssc_mode_e ssc_mode,
    OpenAPI_plmn_id_t *h_plmn_id,
    OpenAPI_serving_network_function_id_t *serving_network_function_id,
    OpenAPI_rat_type_e rat_type,
    char *dnn_id,
    char *start_time,
    char *stop_time,
    OpenAPI_pdu_address_t *pdu_address,
    OpenAPI_model_5_g_multicast_service_t *_5_g_multicast_service
)
{
    OpenAPI_pdu_session_information_t *pdu_session_information_local_var = ogs_malloc(sizeof(OpenAPI_pdu_session_information_t));
    ogs_assert(pdu_session_information_local_var);

    pdu_session_information_local_var->network_slicing_info = network_slicing_info;
    pdu_session_information_local_var->pdu_session_id = pdu_session_id;
    pdu_session_information_local_var->pdu_type = pdu_type;
    pdu_session_information_local_var->ssc_mode = ssc_mode;
    pdu_session_information_local_var->h_plmn_id = h_plmn_id;
    pdu_session_information_local_var->serving_network_function_id = serving_network_function_id;
    pdu_session_information_local_var->rat_type = rat_type;
    pdu_session_information_local_var->dnn_id = dnn_id;
    pdu_session_information_local_var->start_time = start_time;
    pdu_session_information_local_var->stop_time = stop_time;
    pdu_session_information_local_var->pdu_address = pdu_address;
    pdu_session_information_local_var->_5_g_multicast_service = _5_g_multicast_service;

    return pdu_session_information_local_var;
}

void OpenAPI_pdu_session_information_free(OpenAPI_pdu_session_information_t *pdu_session_information)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == pdu_session_information) {
        return;
    }
    if (pdu_session_information->network_slicing_info) {
        OpenAPI_network_slicing_info_free(pdu_session_information->network_slicing_info);
        pdu_session_information->network_slicing_info = NULL;
    }
    if (pdu_session_information->h_plmn_id) {
        OpenAPI_plmn_id_free(pdu_session_information->h_plmn_id);
        pdu_session_information->h_plmn_id = NULL;
    }
    if (pdu_session_information->serving_network_function_id) {
        OpenAPI_serving_network_function_id_free(pdu_session_information->serving_network_function_id);
        pdu_session_information->serving_network_function_id = NULL;
    }
    if (pdu_session_information->dnn_id) {
        ogs_free(pdu_session_information->dnn_id);
        pdu_session_information->dnn_id = NULL;
    }
    if (pdu_session_information->start_time) {
        ogs_free(pdu_session_information->start_time);
        pdu_session_information->start_time = NULL;
    }
    if (pdu_session_information->stop_time) {
        ogs_free(pdu_session_information->stop_time);
        pdu_session_information->stop_time = NULL;
    }
    if (pdu_session_information->pdu_address) {
        OpenAPI_pdu_address_free(pdu_session_information->pdu_address);
        pdu_session_information->pdu_address = NULL;
    }
    if (pdu_session_information->_5_g_multicast_service) {
        OpenAPI_model_5_g_multicast_service_free(pdu_session_information->_5_g_multicast_service);
        pdu_session_information->_5_g_multicast_service = NULL;
    }
    ogs_free(pdu_session_information);
}

cJSON *OpenAPI_pdu_session_information_convertToJSON(OpenAPI_pdu_session_information_t *pdu_session_information)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (pdu_session_information == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [PDUSessionInformation]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (pdu_session_information->network_slicing_info) {
    cJSON *network_slicing_info_local_JSON = OpenAPI_network_slicing_info_convertToJSON(pdu_session_information->network_slicing_info);
    if (network_slicing_info_local_JSON == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [network_slicing_info]");
        goto end;
    }
    cJSON_AddItemToObject(item, "networkSlicingInfo", network_slicing_info_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [network_slicing_info]");
        goto end;
    }
    }

    if (cJSON_AddNumberToObject(item, "pduSessionID", pdu_session_information->pdu_session_id) == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [pdu_session_id]");
        goto end;
    }

    if (pdu_session_information->pdu_type != OpenAPI_pdu_session_type_NULL) {
    if (cJSON_AddStringToObject(item, "pduType", OpenAPI_pdu_session_type_ToString(pdu_session_information->pdu_type)) == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [pdu_type]");
        goto end;
    }
    }

    if (pdu_session_information->ssc_mode != OpenAPI_ssc_mode_NULL) {
    if (cJSON_AddStringToObject(item, "sscMode", OpenAPI_ssc_mode_ToString(pdu_session_information->ssc_mode)) == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [ssc_mode]");
        goto end;
    }
    }

    if (pdu_session_information->h_plmn_id) {
    cJSON *h_plmn_id_local_JSON = OpenAPI_plmn_id_convertToJSON(pdu_session_information->h_plmn_id);
    if (h_plmn_id_local_JSON == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [h_plmn_id]");
        goto end;
    }
    cJSON_AddItemToObject(item, "hPlmnId", h_plmn_id_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [h_plmn_id]");
        goto end;
    }
    }

    if (pdu_session_information->serving_network_function_id) {
    cJSON *serving_network_function_id_local_JSON = OpenAPI_serving_network_function_id_convertToJSON(pdu_session_information->serving_network_function_id);
    if (serving_network_function_id_local_JSON == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [serving_network_function_id]");
        goto end;
    }
    cJSON_AddItemToObject(item, "servingNetworkFunctionID", serving_network_function_id_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [serving_network_function_id]");
        goto end;
    }
    }

    if (pdu_session_information->rat_type != OpenAPI_rat_type_NULL) {
    if (cJSON_AddStringToObject(item, "ratType", OpenAPI_rat_type_ToString(pdu_session_information->rat_type)) == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [rat_type]");
        goto end;
    }
    }

    if (!pdu_session_information->dnn_id) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [dnn_id]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "dnnId", pdu_session_information->dnn_id) == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [dnn_id]");
        goto end;
    }

    if (pdu_session_information->start_time) {
    if (cJSON_AddStringToObject(item, "startTime", pdu_session_information->start_time) == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [start_time]");
        goto end;
    }
    }

    if (pdu_session_information->stop_time) {
    if (cJSON_AddStringToObject(item, "stopTime", pdu_session_information->stop_time) == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [stop_time]");
        goto end;
    }
    }

    if (pdu_session_information->pdu_address) {
    cJSON *pdu_address_local_JSON = OpenAPI_pdu_address_convertToJSON(pdu_session_information->pdu_address);
    if (pdu_address_local_JSON == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [pdu_address]");
        goto end;
    }
    cJSON_AddItemToObject(item, "pduAddress", pdu_address_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [pdu_address]");
        goto end;
    }
    }

    if (pdu_session_information->_5_g_multicast_service) {
    cJSON *_5_g_multicast_service_local_JSON = OpenAPI_model_5_g_multicast_service_convertToJSON(pdu_session_information->_5_g_multicast_service);
    if (_5_g_multicast_service_local_JSON == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [_5_g_multicast_service]");
        goto end;
    }
    cJSON_AddItemToObject(item, "5GMulticastService", _5_g_multicast_service_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed [_5_g_multicast_service]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_pdu_session_information_t *OpenAPI_pdu_session_information_parseFromJSON(cJSON *pdu_session_informationJSON)
{
    OpenAPI_pdu_session_information_t *pdu_session_information_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *network_slicing_info = NULL;
    OpenAPI_network_slicing_info_t *network_slicing_info_local_nonprim = NULL;
    cJSON *pdu_session_id = NULL;
    cJSON *pdu_type = NULL;
    OpenAPI_pdu_session_type_e pdu_typeVariable = 0;
    cJSON *ssc_mode = NULL;
    OpenAPI_ssc_mode_e ssc_modeVariable = 0;
    cJSON *h_plmn_id = NULL;
    OpenAPI_plmn_id_t *h_plmn_id_local_nonprim = NULL;
    cJSON *serving_network_function_id = NULL;
    OpenAPI_serving_network_function_id_t *serving_network_function_id_local_nonprim = NULL;
    cJSON *rat_type = NULL;
    OpenAPI_rat_type_e rat_typeVariable = 0;
    cJSON *dnn_id = NULL;
    cJSON *start_time = NULL;
    cJSON *stop_time = NULL;
    cJSON *pdu_address = NULL;
    OpenAPI_pdu_address_t *pdu_address_local_nonprim = NULL;
    cJSON *_5_g_multicast_service = NULL;
    OpenAPI_model_5_g_multicast_service_t *_5_g_multicast_service_local_nonprim = NULL;
    network_slicing_info = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "networkSlicingInfo");
    if (network_slicing_info) {
    network_slicing_info_local_nonprim = OpenAPI_network_slicing_info_parseFromJSON(network_slicing_info);
    if (!network_slicing_info_local_nonprim) {
        ogs_error("OpenAPI_network_slicing_info_parseFromJSON failed [network_slicing_info]");
        goto end;
    }
    }

    pdu_session_id = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "pduSessionID");
    if (!pdu_session_id) {
        ogs_error("OpenAPI_pdu_session_information_parseFromJSON() failed [pdu_session_id]");
        goto end;
    }
    if (!cJSON_IsNumber(pdu_session_id)) {
        ogs_error("OpenAPI_pdu_session_information_parseFromJSON() failed [pdu_session_id]");
        goto end;
    }

    pdu_type = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "pduType");
    if (pdu_type) {
    if (!cJSON_IsString(pdu_type)) {
        ogs_error("OpenAPI_pdu_session_information_parseFromJSON() failed [pdu_type]");
        goto end;
    }
    pdu_typeVariable = OpenAPI_pdu_session_type_FromString(pdu_type->valuestring);
    }

    ssc_mode = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "sscMode");
    if (ssc_mode) {
    if (!cJSON_IsString(ssc_mode)) {
        ogs_error("OpenAPI_pdu_session_information_parseFromJSON() failed [ssc_mode]");
        goto end;
    }
    ssc_modeVariable = OpenAPI_ssc_mode_FromString(ssc_mode->valuestring);
    }

    h_plmn_id = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "hPlmnId");
    if (h_plmn_id) {
    h_plmn_id_local_nonprim = OpenAPI_plmn_id_parseFromJSON(h_plmn_id);
    if (!h_plmn_id_local_nonprim) {
        ogs_error("OpenAPI_plmn_id_parseFromJSON failed [h_plmn_id]");
        goto end;
    }
    }

    serving_network_function_id = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "servingNetworkFunctionID");
    if (serving_network_function_id) {
    serving_network_function_id_local_nonprim = OpenAPI_serving_network_function_id_parseFromJSON(serving_network_function_id);
    if (!serving_network_function_id_local_nonprim) {
        ogs_error("OpenAPI_serving_network_function_id_parseFromJSON failed [serving_network_function_id]");
        goto end;
    }
    }

    rat_type = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "ratType");
    if (rat_type) {
    if (!cJSON_IsString(rat_type)) {
        ogs_error("OpenAPI_pdu_session_information_parseFromJSON() failed [rat_type]");
        goto end;
    }
    rat_typeVariable = OpenAPI_rat_type_FromString(rat_type->valuestring);
    }

    dnn_id = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "dnnId");
    if (!dnn_id) {
        ogs_error("OpenAPI_pdu_session_information_parseFromJSON() failed [dnn_id]");
        goto end;
    }
    if (!cJSON_IsString(dnn_id)) {
        ogs_error("OpenAPI_pdu_session_information_parseFromJSON() failed [dnn_id]");
        goto end;
    }

    start_time = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "startTime");
    if (start_time) {
    if (!cJSON_IsString(start_time) && !cJSON_IsNull(start_time)) {
        ogs_error("OpenAPI_pdu_session_information_parseFromJSON() failed [start_time]");
        goto end;
    }
    }

    stop_time = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "stopTime");
    if (stop_time) {
    if (!cJSON_IsString(stop_time) && !cJSON_IsNull(stop_time)) {
        ogs_error("OpenAPI_pdu_session_information_parseFromJSON() failed [stop_time]");
        goto end;
    }
    }

    pdu_address = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "pduAddress");
    if (pdu_address) {
    pdu_address_local_nonprim = OpenAPI_pdu_address_parseFromJSON(pdu_address);
    if (!pdu_address_local_nonprim) {
        ogs_error("OpenAPI_pdu_address_parseFromJSON failed [pdu_address]");
        goto end;
    }
    }

    _5_g_multicast_service = cJSON_GetObjectItemCaseSensitive(pdu_session_informationJSON, "5GMulticastService");
    if (_5_g_multicast_service) {
    _5_g_multicast_service_local_nonprim = OpenAPI_model_5_g_multicast_service_parseFromJSON(_5_g_multicast_service);
    if (!_5_g_multicast_service_local_nonprim) {
        ogs_error("OpenAPI_model_5_g_multicast_service_parseFromJSON failed [_5_g_multicast_service]");
        goto end;
    }
    }

    pdu_session_information_local_var = OpenAPI_pdu_session_information_create (
        network_slicing_info ? network_slicing_info_local_nonprim : NULL,
        
        pdu_session_id->valuedouble,
        pdu_type ? pdu_typeVariable : 0,
        ssc_mode ? ssc_modeVariable : 0,
        h_plmn_id ? h_plmn_id_local_nonprim : NULL,
        serving_network_function_id ? serving_network_function_id_local_nonprim : NULL,
        rat_type ? rat_typeVariable : 0,
        ogs_strdup(dnn_id->valuestring),
        start_time && !cJSON_IsNull(start_time) ? ogs_strdup(start_time->valuestring) : NULL,
        stop_time && !cJSON_IsNull(stop_time) ? ogs_strdup(stop_time->valuestring) : NULL,
        pdu_address ? pdu_address_local_nonprim : NULL,
        _5_g_multicast_service ? _5_g_multicast_service_local_nonprim : NULL
    );

    return pdu_session_information_local_var;
end:
    if (network_slicing_info_local_nonprim) {
        OpenAPI_network_slicing_info_free(network_slicing_info_local_nonprim);
        network_slicing_info_local_nonprim = NULL;
    }
    if (h_plmn_id_local_nonprim) {
        OpenAPI_plmn_id_free(h_plmn_id_local_nonprim);
        h_plmn_id_local_nonprim = NULL;
    }
    if (serving_network_function_id_local_nonprim) {
        OpenAPI_serving_network_function_id_free(serving_network_function_id_local_nonprim);
        serving_network_function_id_local_nonprim = NULL;
    }
    if (pdu_address_local_nonprim) {
        OpenAPI_pdu_address_free(pdu_address_local_nonprim);
        pdu_address_local_nonprim = NULL;
    }
    if (_5_g_multicast_service_local_nonprim) {
        OpenAPI_model_5_g_multicast_service_free(_5_g_multicast_service_local_nonprim);
        _5_g_multicast_service_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_pdu_session_information_t *OpenAPI_pdu_session_information_copy(OpenAPI_pdu_session_information_t *dst, OpenAPI_pdu_session_information_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_pdu_session_information_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_pdu_session_information_convertToJSON() failed");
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

    OpenAPI_pdu_session_information_free(dst);
    dst = OpenAPI_pdu_session_information_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

