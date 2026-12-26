/*
 * uav_alt_rpt_failure_cause.h
 *
 * Indicates when the UAV Flight information reporting request failed.
 */

#ifndef _OpenAPI_uav_alt_rpt_failure_cause_H_
#define _OpenAPI_uav_alt_rpt_failure_cause_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { OpenAPI_uav_alt_rpt_failure_cause_NULL = 0, OpenAPI_uav_alt_rpt_failure_cause_AERIAL_UE_FLIGHT_INFORMATION_REPORTING_FAILED, OpenAPI_uav_alt_rpt_failure_cause_AERIAL_UE_FLIGHT_INFORMATION_REPORTING_STOPPED } OpenAPI_uav_alt_rpt_failure_cause_e;

char* OpenAPI_uav_alt_rpt_failure_cause_ToString(OpenAPI_uav_alt_rpt_failure_cause_e uav_alt_rpt_failure_cause);

OpenAPI_uav_alt_rpt_failure_cause_e OpenAPI_uav_alt_rpt_failure_cause_FromString(char* uav_alt_rpt_failure_cause);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_uav_alt_rpt_failure_cause_H_ */

