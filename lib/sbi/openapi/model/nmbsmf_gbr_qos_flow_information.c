
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "nmbsmf_gbr_qos_flow_information.h"

OpenAPI_nmbsmf_gbr_qos_flow_information_t *OpenAPI_nmbsmf_gbr_qos_flow_information_create(
    char *max_fbr_dl,
    char *gua_fbr_dl,
    bool is_max_packet_loss_rate_dl,
    int max_packet_loss_rate_dl
)
{
    OpenAPI_nmbsmf_gbr_qos_flow_information_t *nmbsmf_gbr_qos_flow_information_local_var = ogs_malloc(sizeof(OpenAPI_nmbsmf_gbr_qos_flow_information_t));
    ogs_assert(nmbsmf_gbr_qos_flow_information_local_var);

    nmbsmf_gbr_qos_flow_information_local_var->max_fbr_dl = max_fbr_dl;
    nmbsmf_gbr_qos_flow_information_local_var->gua_fbr_dl = gua_fbr_dl;
    nmbsmf_gbr_qos_flow_information_local_var->is_max_packet_loss_rate_dl = is_max_packet_loss_rate_dl;
    nmbsmf_gbr_qos_flow_information_local_var->max_packet_loss_rate_dl = max_packet_loss_rate_dl;

    return nmbsmf_gbr_qos_flow_information_local_var;
}

void OpenAPI_nmbsmf_gbr_qos_flow_information_free(OpenAPI_nmbsmf_gbr_qos_flow_information_t *nmbsmf_gbr_qos_flow_information)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == nmbsmf_gbr_qos_flow_information) {
        return;
    }
    if (nmbsmf_gbr_qos_flow_information->max_fbr_dl) {
        ogs_free(nmbsmf_gbr_qos_flow_information->max_fbr_dl);
        nmbsmf_gbr_qos_flow_information->max_fbr_dl = NULL;
    }
    if (nmbsmf_gbr_qos_flow_information->gua_fbr_dl) {
        ogs_free(nmbsmf_gbr_qos_flow_information->gua_fbr_dl);
        nmbsmf_gbr_qos_flow_information->gua_fbr_dl = NULL;
    }
    ogs_free(nmbsmf_gbr_qos_flow_information);
}

cJSON *OpenAPI_nmbsmf_gbr_qos_flow_information_convertToJSON(OpenAPI_nmbsmf_gbr_qos_flow_information_t *nmbsmf_gbr_qos_flow_information)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (nmbsmf_gbr_qos_flow_information == NULL) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_convertToJSON() failed [NmbsmfGbrQosFlowInformation]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!nmbsmf_gbr_qos_flow_information->max_fbr_dl) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_convertToJSON() failed [max_fbr_dl]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "maxFbrDl", nmbsmf_gbr_qos_flow_information->max_fbr_dl) == NULL) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_convertToJSON() failed [max_fbr_dl]");
        goto end;
    }

    if (!nmbsmf_gbr_qos_flow_information->gua_fbr_dl) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_convertToJSON() failed [gua_fbr_dl]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "guaFbrDl", nmbsmf_gbr_qos_flow_information->gua_fbr_dl) == NULL) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_convertToJSON() failed [gua_fbr_dl]");
        goto end;
    }

    if (nmbsmf_gbr_qos_flow_information->is_max_packet_loss_rate_dl) {
    if (cJSON_AddNumberToObject(item, "maxPacketLossRateDl", nmbsmf_gbr_qos_flow_information->max_packet_loss_rate_dl) == NULL) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_convertToJSON() failed [max_packet_loss_rate_dl]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_nmbsmf_gbr_qos_flow_information_t *OpenAPI_nmbsmf_gbr_qos_flow_information_parseFromJSON(cJSON *nmbsmf_gbr_qos_flow_informationJSON)
{
    OpenAPI_nmbsmf_gbr_qos_flow_information_t *nmbsmf_gbr_qos_flow_information_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *max_fbr_dl = NULL;
    cJSON *gua_fbr_dl = NULL;
    cJSON *max_packet_loss_rate_dl = NULL;
    max_fbr_dl = cJSON_GetObjectItemCaseSensitive(nmbsmf_gbr_qos_flow_informationJSON, "maxFbrDl");
    if (!max_fbr_dl) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_parseFromJSON() failed [max_fbr_dl]");
        goto end;
    }
    if (!cJSON_IsString(max_fbr_dl)) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_parseFromJSON() failed [max_fbr_dl]");
        goto end;
    }

    gua_fbr_dl = cJSON_GetObjectItemCaseSensitive(nmbsmf_gbr_qos_flow_informationJSON, "guaFbrDl");
    if (!gua_fbr_dl) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_parseFromJSON() failed [gua_fbr_dl]");
        goto end;
    }
    if (!cJSON_IsString(gua_fbr_dl)) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_parseFromJSON() failed [gua_fbr_dl]");
        goto end;
    }

    max_packet_loss_rate_dl = cJSON_GetObjectItemCaseSensitive(nmbsmf_gbr_qos_flow_informationJSON, "maxPacketLossRateDl");
    if (max_packet_loss_rate_dl) {
    if (!cJSON_IsNumber(max_packet_loss_rate_dl)) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_parseFromJSON() failed [max_packet_loss_rate_dl]");
        goto end;
    }
    }

    nmbsmf_gbr_qos_flow_information_local_var = OpenAPI_nmbsmf_gbr_qos_flow_information_create (
        ogs_strdup(max_fbr_dl->valuestring),
        ogs_strdup(gua_fbr_dl->valuestring),
        max_packet_loss_rate_dl ? true : false,
        max_packet_loss_rate_dl ? max_packet_loss_rate_dl->valuedouble : 0
    );

    return nmbsmf_gbr_qos_flow_information_local_var;
end:
    return NULL;
}

OpenAPI_nmbsmf_gbr_qos_flow_information_t *OpenAPI_nmbsmf_gbr_qos_flow_information_copy(OpenAPI_nmbsmf_gbr_qos_flow_information_t *dst, OpenAPI_nmbsmf_gbr_qos_flow_information_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_nmbsmf_gbr_qos_flow_information_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_nmbsmf_gbr_qos_flow_information_convertToJSON() failed");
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

    OpenAPI_nmbsmf_gbr_qos_flow_information_free(dst);
    dst = OpenAPI_nmbsmf_gbr_qos_flow_information_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

