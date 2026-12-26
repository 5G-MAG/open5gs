
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "ue_signalling_type.h"

char* OpenAPI_ue_signalling_type_ToString(OpenAPI_ue_signalling_type_e ue_signalling_type)
{
    const char *ue_signalling_typeArray[] =  { "NULL", "INITIAL_REGISTRATION", "PERIODIC_REGISTRATION", "MOBILITY_REGISTRATION", "SERVICE_REQUEST", "UL_NAS_TRANSPORT" };
    size_t sizeofArray = sizeof(ue_signalling_typeArray) / sizeof(ue_signalling_typeArray[0]);
    if (ue_signalling_type < sizeofArray)
        return (char *)ue_signalling_typeArray[ue_signalling_type];
    else
        return (char *)"Unknown";
}

OpenAPI_ue_signalling_type_e OpenAPI_ue_signalling_type_FromString(char* ue_signalling_type)
{
    int stringToReturn = 0;
    const char *ue_signalling_typeArray[] =  { "NULL", "INITIAL_REGISTRATION", "PERIODIC_REGISTRATION", "MOBILITY_REGISTRATION", "SERVICE_REQUEST", "UL_NAS_TRANSPORT" };
    size_t sizeofArray = sizeof(ue_signalling_typeArray) / sizeof(ue_signalling_typeArray[0]);
    while (stringToReturn < sizeofArray) {
        if (strcmp(ue_signalling_type, ue_signalling_typeArray[stringToReturn]) == 0) {
            return stringToReturn;
        }
        stringToReturn++;
    }
    return 0;
}

