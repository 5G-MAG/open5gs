/*
 * state_change_type.h
 *
 * The state change type.
 */

#ifndef _OpenAPI_state_change_type_H_
#define _OpenAPI_state_change_type_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { OpenAPI_state_change_type_NULL = 0, OpenAPI_state_change_type_ACCESS_TYPE_CHANGE_TO_3GPP_ACCESS, OpenAPI_state_change_type_ACCESS_TYPE_CHANGE_TO_NON3GPP_ACCESS, OpenAPI_state_change_type_RM_STATE_CHANGE_TO_RM_DEREGISTERED, OpenAPI_state_change_type_RM_STATE_CHANGE_TO_RM_REGISTERED, OpenAPI_state_change_type_CM_STATE_CHANGE_TO_CM_IDLE, OpenAPI_state_change_type_CM_STATE_CHANGE_TO_CM_CONNECTED, OpenAPI_state_change_type_HANDOVER, OpenAPI_state_change_type_MOBILITY_REGISTRATION_UPDATE } OpenAPI_state_change_type_e;

char* OpenAPI_state_change_type_ToString(OpenAPI_state_change_type_e state_change_type);

OpenAPI_state_change_type_e OpenAPI_state_change_type_FromString(char* state_change_type);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_state_change_type_H_ */

