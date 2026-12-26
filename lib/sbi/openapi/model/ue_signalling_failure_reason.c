
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "ue_signalling_failure_reason.h"

char* OpenAPI_ue_signalling_failure_reason_ToString(OpenAPI_ue_signalling_failure_reason_e ue_signalling_failure_reason)
{
    const char *ue_signalling_failure_reasonArray[] =  { "NULL", "SUBSCRIPTION_REJECT", "AUTHENTICATION_FAILURE", "SECURITY_MODE_REJECT", "MISSING_OR_INVALID_INFORMATION", "CONGESTION_REJECT", "POLICY_REJECT", "RESOURCES_EXHAUSTED", "INTERNAL_ERROR", "UNSPECIFIED" };
    size_t sizeofArray = sizeof(ue_signalling_failure_reasonArray) / sizeof(ue_signalling_failure_reasonArray[0]);
    if (ue_signalling_failure_reason < sizeofArray)
        return (char *)ue_signalling_failure_reasonArray[ue_signalling_failure_reason];
    else
        return (char *)"Unknown";
}

OpenAPI_ue_signalling_failure_reason_e OpenAPI_ue_signalling_failure_reason_FromString(char* ue_signalling_failure_reason)
{
    int stringToReturn = 0;
    const char *ue_signalling_failure_reasonArray[] =  { "NULL", "SUBSCRIPTION_REJECT", "AUTHENTICATION_FAILURE", "SECURITY_MODE_REJECT", "MISSING_OR_INVALID_INFORMATION", "CONGESTION_REJECT", "POLICY_REJECT", "RESOURCES_EXHAUSTED", "INTERNAL_ERROR", "UNSPECIFIED" };
    size_t sizeofArray = sizeof(ue_signalling_failure_reasonArray) / sizeof(ue_signalling_failure_reasonArray[0]);
    while (stringToReturn < sizeofArray) {
        if (strcmp(ue_signalling_failure_reason, ue_signalling_failure_reasonArray[stringToReturn]) == 0) {
            return stringToReturn;
        }
        stringToReturn++;
    }
    return 0;
}

