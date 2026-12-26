/*
 * model_5_gs_user_state_info.h
 *
 * Represents the 5GS User state of the UE for an access type
 */

#ifndef _OpenAPI_model_5_gs_user_state_info_H_
#define _OpenAPI_model_5_gs_user_state_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_model_5_gs_user_state_info_s OpenAPI_model_5_gs_user_state_info_t;
#include "access_type.h"
#include "model_5_gs_user_state.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_model_5_gs_user_state_info_s {
    OpenAPI_model_5_gs_user_state_e _5gs_user_state;
    OpenAPI_access_type_e access_type;
};

OpenAPI_model_5_gs_user_state_info_t *OpenAPI_model_5_gs_user_state_info_create(
    OpenAPI_model_5_gs_user_state_e _5gs_user_state,
    OpenAPI_access_type_e access_type
);
void OpenAPI_model_5_gs_user_state_info_free(OpenAPI_model_5_gs_user_state_info_t *model_5_gs_user_state_info);
OpenAPI_model_5_gs_user_state_info_t *OpenAPI_model_5_gs_user_state_info_parseFromJSON(cJSON *model_5_gs_user_state_infoJSON);
cJSON *OpenAPI_model_5_gs_user_state_info_convertToJSON(OpenAPI_model_5_gs_user_state_info_t *model_5_gs_user_state_info);
OpenAPI_model_5_gs_user_state_info_t *OpenAPI_model_5_gs_user_state_info_copy(OpenAPI_model_5_gs_user_state_info_t *dst, OpenAPI_model_5_gs_user_state_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_model_5_gs_user_state_info_H_ */

