
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "state_change_type.h"

char* OpenAPI_state_change_type_ToString(OpenAPI_state_change_type_e state_change_type)
{
    const char *state_change_typeArray[] =  { "NULL", "ACCESS_TYPE_CHANGE_TO_3GPP_ACCESS", "ACCESS_TYPE_CHANGE_TO_NON3GPP_ACCESS", "RM_STATE_CHANGE_TO_RM_DEREGISTERED", "RM_STATE_CHANGE_TO_RM_REGISTERED", "CM_STATE_CHANGE_TO_CM_IDLE", "CM_STATE_CHANGE_TO_CM_CONNECTED", "HANDOVER", "MOBILITY_REGISTRATION_UPDATE" };
    size_t sizeofArray = sizeof(state_change_typeArray) / sizeof(state_change_typeArray[0]);
    if (state_change_type < sizeofArray)
        return (char *)state_change_typeArray[state_change_type];
    else
        return (char *)"Unknown";
}

OpenAPI_state_change_type_e OpenAPI_state_change_type_FromString(char* state_change_type)
{
    int stringToReturn = 0;
    const char *state_change_typeArray[] =  { "NULL", "ACCESS_TYPE_CHANGE_TO_3GPP_ACCESS", "ACCESS_TYPE_CHANGE_TO_NON3GPP_ACCESS", "RM_STATE_CHANGE_TO_RM_DEREGISTERED", "RM_STATE_CHANGE_TO_RM_REGISTERED", "CM_STATE_CHANGE_TO_CM_IDLE", "CM_STATE_CHANGE_TO_CM_CONNECTED", "HANDOVER", "MOBILITY_REGISTRATION_UPDATE" };
    size_t sizeofArray = sizeof(state_change_typeArray) / sizeof(state_change_typeArray[0]);
    while (stringToReturn < sizeofArray) {
        if (strcmp(state_change_type, state_change_typeArray[stringToReturn]) == 0) {
            return stringToReturn;
        }
        stringToReturn++;
    }
    return 0;
}

