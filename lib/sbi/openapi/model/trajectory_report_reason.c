
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "trajectory_report_reason.h"

char* OpenAPI_trajectory_report_reason_ToString(OpenAPI_trajectory_report_reason_e trajectory_report_reason)
{
    const char *trajectory_report_reasonArray[] =  { "NULL", "TRAJECTORY_DEVIATED", "TRAJECTORY_SEGMENT_CHANGE" };
    size_t sizeofArray = sizeof(trajectory_report_reasonArray) / sizeof(trajectory_report_reasonArray[0]);
    if (trajectory_report_reason < sizeofArray)
        return (char *)trajectory_report_reasonArray[trajectory_report_reason];
    else
        return (char *)"Unknown";
}

OpenAPI_trajectory_report_reason_e OpenAPI_trajectory_report_reason_FromString(char* trajectory_report_reason)
{
    int stringToReturn = 0;
    const char *trajectory_report_reasonArray[] =  { "NULL", "TRAJECTORY_DEVIATED", "TRAJECTORY_SEGMENT_CHANGE" };
    size_t sizeofArray = sizeof(trajectory_report_reasonArray) / sizeof(trajectory_report_reasonArray[0]);
    while (stringToReturn < sizeofArray) {
        if (strcmp(trajectory_report_reason, trajectory_report_reasonArray[stringToReturn]) == 0) {
            return stringToReturn;
        }
        stringToReturn++;
    }
    return 0;
}

