/*
 * model_5_gs_user_state.h
 *
 * Describes the 5GS User State of a UE
 */

#ifndef _OpenAPI_model_5_gs_user_state_H_
#define _OpenAPI_model_5_gs_user_state_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { OpenAPI_model_5_gs_user_state_NULL = 0, OpenAPI_model_5_gs_user_state_DEREGISTERED, OpenAPI_model_5_gs_user_state_CONNECTED_NOT_REACHABLE_FOR_PAGING, OpenAPI_model_5_gs_user_state_CONNECTED_REACHABLE_FOR_PAGING, OpenAPI_model_5_gs_user_state_NOT_PROVIDED_FROM_AMF } OpenAPI_model_5_gs_user_state_e;

char* OpenAPI_model_5_gs_user_state_ToString(OpenAPI_model_5_gs_user_state_e model_5_gs_user_state);

OpenAPI_model_5_gs_user_state_e OpenAPI_model_5_gs_user_state_FromString(char* model_5_gs_user_state);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_model_5_gs_user_state_H_ */

