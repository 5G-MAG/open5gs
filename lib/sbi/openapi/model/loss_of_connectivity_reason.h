/*
 * loss_of_connectivity_reason.h
 *
 * Describes the reason for loss of connectivity
 */

#ifndef _OpenAPI_loss_of_connectivity_reason_H_
#define _OpenAPI_loss_of_connectivity_reason_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { OpenAPI_loss_of_connectivity_reason_NULL = 0, OpenAPI_loss_of_connectivity_reason_DEREGISTERED, OpenAPI_loss_of_connectivity_reason_MAX_DETECTION_TIME_EXPIRED, OpenAPI_loss_of_connectivity_reason_PURGED, OpenAPI_loss_of_connectivity_reason_UNAVAILABLE_PERIOD } OpenAPI_loss_of_connectivity_reason_e;

char* OpenAPI_loss_of_connectivity_reason_ToString(OpenAPI_loss_of_connectivity_reason_e loss_of_connectivity_reason);

OpenAPI_loss_of_connectivity_reason_e OpenAPI_loss_of_connectivity_reason_FromString(char* loss_of_connectivity_reason);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_loss_of_connectivity_reason_H_ */

