/*
 * enable_group_reachability_req_data.h
 *
 * Data within the Enable Group Reachability Request
 */

#ifndef _OpenAPI_enable_group_reachability_req_data_H_
#define _OpenAPI_enable_group_reachability_req_data_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_enable_group_reachability_req_data_s OpenAPI_enable_group_reachability_req_data_t;
#include "arp.h"
#include "mbs_service_area.h"
#include "mbs_service_area_info.h"
#include "tmgi.h"
#include "ue_info.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_enable_group_reachability_req_data_s {
    OpenAPI_list_t *ue_info_list;
    struct OpenAPI_tmgi_s *tmgi;
    char *reachability_notify_uri;
    bool is_mbs_service_area_null;
    struct OpenAPI_mbs_service_area_s *mbs_service_area;
    OpenAPI_list_t *mbs_service_area_info_list;
    struct OpenAPI_arp_s *arp;
    bool is__5qi;
    int _5qi;
    char *supported_features;
};

OpenAPI_enable_group_reachability_req_data_t *OpenAPI_enable_group_reachability_req_data_create(
    OpenAPI_list_t *ue_info_list,
    OpenAPI_tmgi_t *tmgi,
    char *reachability_notify_uri,
    bool is_mbs_service_area_null,
    OpenAPI_mbs_service_area_t *mbs_service_area,
    OpenAPI_list_t *mbs_service_area_info_list,
    OpenAPI_arp_t *arp,
    bool is__5qi,
    int _5qi,
    char *supported_features
);
void OpenAPI_enable_group_reachability_req_data_free(OpenAPI_enable_group_reachability_req_data_t *enable_group_reachability_req_data);
OpenAPI_enable_group_reachability_req_data_t *OpenAPI_enable_group_reachability_req_data_parseFromJSON(cJSON *enable_group_reachability_req_dataJSON);
cJSON *OpenAPI_enable_group_reachability_req_data_convertToJSON(OpenAPI_enable_group_reachability_req_data_t *enable_group_reachability_req_data);
OpenAPI_enable_group_reachability_req_data_t *OpenAPI_enable_group_reachability_req_data_copy(OpenAPI_enable_group_reachability_req_data_t *dst, OpenAPI_enable_group_reachability_req_data_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_enable_group_reachability_req_data_H_ */

