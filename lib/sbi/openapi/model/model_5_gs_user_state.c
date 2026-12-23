
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "model_5_gs_user_state.h"

char* OpenAPI_model_5_gs_user_state_ToString(OpenAPI_model_5_gs_user_state_e model_5_gs_user_state)
{
    const char *model_5_gs_user_stateArray[] =  { "NULL", "DEREGISTERED", "CONNECTED_NOT_REACHABLE_FOR_PAGING", "CONNECTED_REACHABLE_FOR_PAGING", "NOT_PROVIDED_FROM_AMF" };
    size_t sizeofArray = sizeof(model_5_gs_user_stateArray) / sizeof(model_5_gs_user_stateArray[0]);
    if (model_5_gs_user_state < sizeofArray)
        return (char *)model_5_gs_user_stateArray[model_5_gs_user_state];
    else
        return (char *)"Unknown";
}

OpenAPI_model_5_gs_user_state_e OpenAPI_model_5_gs_user_state_FromString(char* model_5_gs_user_state)
{
    int stringToReturn = 0;
    const char *model_5_gs_user_stateArray[] =  { "NULL", "DEREGISTERED", "CONNECTED_NOT_REACHABLE_FOR_PAGING", "CONNECTED_REACHABLE_FOR_PAGING", "NOT_PROVIDED_FROM_AMF" };
    size_t sizeofArray = sizeof(model_5_gs_user_stateArray) / sizeof(model_5_gs_user_stateArray[0]);
    while (stringToReturn < sizeofArray) {
        if (strcmp(model_5_gs_user_state, model_5_gs_user_stateArray[stringToReturn]) == 0) {
            return stringToReturn;
        }
        stringToReturn++;
    }
    return 0;
}

