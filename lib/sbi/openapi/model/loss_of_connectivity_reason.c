
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "loss_of_connectivity_reason.h"

char* OpenAPI_loss_of_connectivity_reason_ToString(OpenAPI_loss_of_connectivity_reason_e loss_of_connectivity_reason)
{
    const char *loss_of_connectivity_reasonArray[] =  { "NULL", "DEREGISTERED", "MAX_DETECTION_TIME_EXPIRED", "PURGED", "UNAVAILABLE_PERIOD" };
    size_t sizeofArray = sizeof(loss_of_connectivity_reasonArray) / sizeof(loss_of_connectivity_reasonArray[0]);
    if (loss_of_connectivity_reason < sizeofArray)
        return (char *)loss_of_connectivity_reasonArray[loss_of_connectivity_reason];
    else
        return (char *)"Unknown";
}

OpenAPI_loss_of_connectivity_reason_e OpenAPI_loss_of_connectivity_reason_FromString(char* loss_of_connectivity_reason)
{
    int stringToReturn = 0;
    const char *loss_of_connectivity_reasonArray[] =  { "NULL", "DEREGISTERED", "MAX_DETECTION_TIME_EXPIRED", "PURGED", "UNAVAILABLE_PERIOD" };
    size_t sizeofArray = sizeof(loss_of_connectivity_reasonArray) / sizeof(loss_of_connectivity_reasonArray[0]);
    while (stringToReturn < sizeofArray) {
        if (strcmp(loss_of_connectivity_reason, loss_of_connectivity_reasonArray[stringToReturn]) == 0) {
            return stringToReturn;
        }
        stringToReturn++;
    }
    return 0;
}

