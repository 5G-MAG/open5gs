/*
 * nmbsmf_qos_flow_add_modify_request_item.h
 *
 * Individual MBS QoS flow requested to be created or modified
 */

#ifndef _OpenAPI_nmbsmf_qos_flow_add_modify_request_item_H_
#define _OpenAPI_nmbsmf_qos_flow_add_modify_request_item_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_nmbsmf_qos_flow_add_modify_request_item_s OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t;
#include "nmbsmf_qos_flow_profile.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_nmbsmf_qos_flow_add_modify_request_item_s {
    int qfi;
    struct OpenAPI_nmbsmf_qos_flow_profile_s *qos_flow_profile;
};

OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *OpenAPI_nmbsmf_qos_flow_add_modify_request_item_create(
    int qfi,
    OpenAPI_nmbsmf_qos_flow_profile_t *qos_flow_profile
);
void OpenAPI_nmbsmf_qos_flow_add_modify_request_item_free(OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *nmbsmf_qos_flow_add_modify_request_item);
OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *OpenAPI_nmbsmf_qos_flow_add_modify_request_item_parseFromJSON(cJSON *nmbsmf_qos_flow_add_modify_request_itemJSON);
cJSON *OpenAPI_nmbsmf_qos_flow_add_modify_request_item_convertToJSON(OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *nmbsmf_qos_flow_add_modify_request_item);
OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *OpenAPI_nmbsmf_qos_flow_add_modify_request_item_copy(OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *dst, OpenAPI_nmbsmf_qos_flow_add_modify_request_item_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_nmbsmf_qos_flow_add_modify_request_item_H_ */

