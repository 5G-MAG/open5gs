/*
 * enable_group_reachability_rsp_data.h
 *
 * Data within the Enable Group Reachability Response
 */

#ifndef _OpenAPI_enable_group_reachability_rsp_data_H_
#define _OpenAPI_enable_group_reachability_rsp_data_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_enable_group_reachability_rsp_data_s OpenAPI_enable_group_reachability_rsp_data_t;

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_enable_group_reachability_rsp_data_s {
    OpenAPI_list_t *ue_connected_list;
    char *supported_features;
};

OpenAPI_enable_group_reachability_rsp_data_t *OpenAPI_enable_group_reachability_rsp_data_create(
    OpenAPI_list_t *ue_connected_list,
    char *supported_features
);
void OpenAPI_enable_group_reachability_rsp_data_free(OpenAPI_enable_group_reachability_rsp_data_t *enable_group_reachability_rsp_data);
OpenAPI_enable_group_reachability_rsp_data_t *OpenAPI_enable_group_reachability_rsp_data_parseFromJSON(cJSON *enable_group_reachability_rsp_dataJSON);
cJSON *OpenAPI_enable_group_reachability_rsp_data_convertToJSON(OpenAPI_enable_group_reachability_rsp_data_t *enable_group_reachability_rsp_data);
OpenAPI_enable_group_reachability_rsp_data_t *OpenAPI_enable_group_reachability_rsp_data_copy(OpenAPI_enable_group_reachability_rsp_data_t *dst, OpenAPI_enable_group_reachability_rsp_data_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_enable_group_reachability_rsp_data_H_ */

