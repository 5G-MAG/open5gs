/*
 * reachability_notification_data.h
 *
 * Data within the UE Reachability Info Notify
 */

#ifndef _OpenAPI_reachability_notification_data_H_
#define _OpenAPI_reachability_notification_data_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_reachability_notification_data_s OpenAPI_reachability_notification_data_t;
#include "reachable_ue_info.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_reachability_notification_data_s {
    OpenAPI_list_t *reachable_ue_list;
    OpenAPI_list_t *unreachable_ue_list;
};

OpenAPI_reachability_notification_data_t *OpenAPI_reachability_notification_data_create(
    OpenAPI_list_t *reachable_ue_list,
    OpenAPI_list_t *unreachable_ue_list
);
void OpenAPI_reachability_notification_data_free(OpenAPI_reachability_notification_data_t *reachability_notification_data);
OpenAPI_reachability_notification_data_t *OpenAPI_reachability_notification_data_parseFromJSON(cJSON *reachability_notification_dataJSON);
cJSON *OpenAPI_reachability_notification_data_convertToJSON(OpenAPI_reachability_notification_data_t *reachability_notification_data);
OpenAPI_reachability_notification_data_t *OpenAPI_reachability_notification_data_copy(OpenAPI_reachability_notification_data_t *dst, OpenAPI_reachability_notification_data_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_reachability_notification_data_H_ */

