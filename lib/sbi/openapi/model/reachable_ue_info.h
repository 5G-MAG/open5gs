/*
 * reachable_ue_info.h
 *
 * Contains the reachable UE Information
 */

#ifndef _OpenAPI_reachable_ue_info_H_
#define _OpenAPI_reachable_ue_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_reachable_ue_info_s OpenAPI_reachable_ue_info_t;
#include "user_location.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_reachable_ue_info_s {
    OpenAPI_list_t *ue_list;
    struct OpenAPI_user_location_s *user_location;
};

OpenAPI_reachable_ue_info_t *OpenAPI_reachable_ue_info_create(
    OpenAPI_list_t *ue_list,
    OpenAPI_user_location_t *user_location
);
void OpenAPI_reachable_ue_info_free(OpenAPI_reachable_ue_info_t *reachable_ue_info);
OpenAPI_reachable_ue_info_t *OpenAPI_reachable_ue_info_parseFromJSON(cJSON *reachable_ue_infoJSON);
cJSON *OpenAPI_reachable_ue_info_convertToJSON(OpenAPI_reachable_ue_info_t *reachable_ue_info);
OpenAPI_reachable_ue_info_t *OpenAPI_reachable_ue_info_copy(OpenAPI_reachable_ue_info_t *dst, OpenAPI_reachable_ue_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_reachable_ue_info_H_ */

