
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "sub_termination_reason.h"

char* OpenAPI_sub_termination_reason_ToString(OpenAPI_sub_termination_reason_e sub_termination_reason)
{
    const char *sub_termination_reasonArray[] =  { "NULL", "INVALID_SUBSCRIPTION", "SUBSCRIPTION_NOT_AUTHORIZED", "CONFLICT_SUBSCRIPTION" };
    size_t sizeofArray = sizeof(sub_termination_reasonArray) / sizeof(sub_termination_reasonArray[0]);
    if (sub_termination_reason < sizeofArray)
        return (char *)sub_termination_reasonArray[sub_termination_reason];
    else
        return (char *)"Unknown";
}

OpenAPI_sub_termination_reason_e OpenAPI_sub_termination_reason_FromString(char* sub_termination_reason)
{
    int stringToReturn = 0;
    const char *sub_termination_reasonArray[] =  { "NULL", "INVALID_SUBSCRIPTION", "SUBSCRIPTION_NOT_AUTHORIZED", "CONFLICT_SUBSCRIPTION" };
    size_t sizeofArray = sizeof(sub_termination_reasonArray) / sizeof(sub_termination_reasonArray[0]);
    while (stringToReturn < sizeofArray) {
        if (strcmp(sub_termination_reason, sub_termination_reasonArray[stringToReturn]) == 0) {
            return stringToReturn;
        }
        stringToReturn++;
    }
    return 0;
}

