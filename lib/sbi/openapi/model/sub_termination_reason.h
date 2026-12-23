/*
 * sub_termination_reason.h
 *
 * Subscription Termination Reason.
 */

#ifndef _OpenAPI_sub_termination_reason_H_
#define _OpenAPI_sub_termination_reason_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { OpenAPI_sub_termination_reason_NULL = 0, OpenAPI_sub_termination_reason_INVALID_SUBSCRIPTION, OpenAPI_sub_termination_reason_SUBSCRIPTION_NOT_AUTHORIZED, OpenAPI_sub_termination_reason_CONFLICT_SUBSCRIPTION } OpenAPI_sub_termination_reason_e;

char* OpenAPI_sub_termination_reason_ToString(OpenAPI_sub_termination_reason_e sub_termination_reason);

OpenAPI_sub_termination_reason_e OpenAPI_sub_termination_reason_FromString(char* sub_termination_reason);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_sub_termination_reason_H_ */

