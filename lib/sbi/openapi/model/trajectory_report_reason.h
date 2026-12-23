/*
 * trajectory_report_reason.h
 *
 * Trajectory Tracking Event Report Reason.
 */

#ifndef _OpenAPI_trajectory_report_reason_H_
#define _OpenAPI_trajectory_report_reason_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { OpenAPI_trajectory_report_reason_NULL = 0, OpenAPI_trajectory_report_reason_TRAJECTORY_DEVIATED, OpenAPI_trajectory_report_reason_TRAJECTORY_SEGMENT_CHANGE } OpenAPI_trajectory_report_reason_e;

char* OpenAPI_trajectory_report_reason_ToString(OpenAPI_trajectory_report_reason_e trajectory_report_reason);

OpenAPI_trajectory_report_reason_e OpenAPI_trajectory_report_reason_FromString(char* trajectory_report_reason);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_trajectory_report_reason_H_ */

