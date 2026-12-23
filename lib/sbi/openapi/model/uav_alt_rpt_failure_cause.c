
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "uav_alt_rpt_failure_cause.h"

char* OpenAPI_uav_alt_rpt_failure_cause_ToString(OpenAPI_uav_alt_rpt_failure_cause_e uav_alt_rpt_failure_cause)
{
    const char *uav_alt_rpt_failure_causeArray[] =  { "NULL", "AERIAL_UE_FLIGHT_INFORMATION_REPORTING_FAILED", "AERIAL_UE_FLIGHT_INFORMATION_REPORTING_STOPPED" };
    size_t sizeofArray = sizeof(uav_alt_rpt_failure_causeArray) / sizeof(uav_alt_rpt_failure_causeArray[0]);
    if (uav_alt_rpt_failure_cause < sizeofArray)
        return (char *)uav_alt_rpt_failure_causeArray[uav_alt_rpt_failure_cause];
    else
        return (char *)"Unknown";
}

OpenAPI_uav_alt_rpt_failure_cause_e OpenAPI_uav_alt_rpt_failure_cause_FromString(char* uav_alt_rpt_failure_cause)
{
    int stringToReturn = 0;
    const char *uav_alt_rpt_failure_causeArray[] =  { "NULL", "AERIAL_UE_FLIGHT_INFORMATION_REPORTING_FAILED", "AERIAL_UE_FLIGHT_INFORMATION_REPORTING_STOPPED" };
    size_t sizeofArray = sizeof(uav_alt_rpt_failure_causeArray) / sizeof(uav_alt_rpt_failure_causeArray[0]);
    while (stringToReturn < sizeofArray) {
        if (strcmp(uav_alt_rpt_failure_cause, uav_alt_rpt_failure_causeArray[stringToReturn]) == 0) {
            return stringToReturn;
        }
        stringToReturn++;
    }
    return 0;
}

