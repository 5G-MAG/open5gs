/*
 * ue_state_info.h
 *
 * statistics related to UE state information.
 */

#ifndef _OpenAPI_ue_state_info_H_
#define _OpenAPI_ue_state_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_ue_state_info_s OpenAPI_ue_state_info_t;
#include "state_change_type.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_ue_state_info_s {
    OpenAPI_state_change_type_e state_change_type;
    bool is_count;
    int count;
};

OpenAPI_ue_state_info_t *OpenAPI_ue_state_info_create(
    OpenAPI_state_change_type_e state_change_type,
    bool is_count,
    int count
);
void OpenAPI_ue_state_info_free(OpenAPI_ue_state_info_t *ue_state_info);
OpenAPI_ue_state_info_t *OpenAPI_ue_state_info_parseFromJSON(cJSON *ue_state_infoJSON);
cJSON *OpenAPI_ue_state_info_convertToJSON(OpenAPI_ue_state_info_t *ue_state_info);
OpenAPI_ue_state_info_t *OpenAPI_ue_state_info_copy(OpenAPI_ue_state_info_t *dst, OpenAPI_ue_state_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_ue_state_info_H_ */

