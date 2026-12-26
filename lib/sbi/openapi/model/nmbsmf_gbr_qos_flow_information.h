/*
 * nmbsmf_gbr_qos_flow_information.h
 *
 * GBR MBS QoS flow information
 */

#ifndef _OpenAPI_nmbsmf_gbr_qos_flow_information_H_
#define _OpenAPI_nmbsmf_gbr_qos_flow_information_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_nmbsmf_gbr_qos_flow_information_s OpenAPI_nmbsmf_gbr_qos_flow_information_t;

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_nmbsmf_gbr_qos_flow_information_s {
    char *max_fbr_dl;
    char *gua_fbr_dl;
    bool is_max_packet_loss_rate_dl;
    int max_packet_loss_rate_dl;
};

OpenAPI_nmbsmf_gbr_qos_flow_information_t *OpenAPI_nmbsmf_gbr_qos_flow_information_create(
    char *max_fbr_dl,
    char *gua_fbr_dl,
    bool is_max_packet_loss_rate_dl,
    int max_packet_loss_rate_dl
);
void OpenAPI_nmbsmf_gbr_qos_flow_information_free(OpenAPI_nmbsmf_gbr_qos_flow_information_t *nmbsmf_gbr_qos_flow_information);
OpenAPI_nmbsmf_gbr_qos_flow_information_t *OpenAPI_nmbsmf_gbr_qos_flow_information_parseFromJSON(cJSON *nmbsmf_gbr_qos_flow_informationJSON);
cJSON *OpenAPI_nmbsmf_gbr_qos_flow_information_convertToJSON(OpenAPI_nmbsmf_gbr_qos_flow_information_t *nmbsmf_gbr_qos_flow_information);
OpenAPI_nmbsmf_gbr_qos_flow_information_t *OpenAPI_nmbsmf_gbr_qos_flow_information_copy(OpenAPI_nmbsmf_gbr_qos_flow_information_t *dst, OpenAPI_nmbsmf_gbr_qos_flow_information_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_nmbsmf_gbr_qos_flow_information_H_ */

