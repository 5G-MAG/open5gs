/*
 * ue_signalling_failure_reason.h
 *
 * Reason of failed responses of UE/RAN.
 */

#ifndef _OpenAPI_ue_signalling_failure_reason_H_
#define _OpenAPI_ue_signalling_failure_reason_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { OpenAPI_ue_signalling_failure_reason_NULL = 0, OpenAPI_ue_signalling_failure_reason_SUBSCRIPTION_REJECT, OpenAPI_ue_signalling_failure_reason_AUTHENTICATION_FAILURE, OpenAPI_ue_signalling_failure_reason_SECURITY_MODE_REJECT, OpenAPI_ue_signalling_failure_reason_MISSING_OR_INVALID_INFORMATION, OpenAPI_ue_signalling_failure_reason_CONGESTION_REJECT, OpenAPI_ue_signalling_failure_reason_POLICY_REJECT, OpenAPI_ue_signalling_failure_reason_RESOURCES_EXHAUSTED, OpenAPI_ue_signalling_failure_reason_INTERNAL_ERROR, OpenAPI_ue_signalling_failure_reason_UNSPECIFIED } OpenAPI_ue_signalling_failure_reason_e;

char* OpenAPI_ue_signalling_failure_reason_ToString(OpenAPI_ue_signalling_failure_reason_e ue_signalling_failure_reason);

OpenAPI_ue_signalling_failure_reason_e OpenAPI_ue_signalling_failure_reason_FromString(char* ue_signalling_failure_reason);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_ue_signalling_failure_reason_H_ */

