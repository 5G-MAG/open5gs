/*
 * communication_failure.h
 *
 * Describes a communication failure detected by AMF
 */

#ifndef _OpenAPI_communication_failure_H_
#define _OpenAPI_communication_failure_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_communication_failure_s OpenAPI_communication_failure_t;
#include "ng_ap_cause.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_communication_failure_s {
    char *nas_release_code;
    struct OpenAPI_ng_ap_cause_s *ran_release_code;
};

OpenAPI_communication_failure_t *OpenAPI_communication_failure_create(
    char *nas_release_code,
    OpenAPI_ng_ap_cause_t *ran_release_code
);
void OpenAPI_communication_failure_free(OpenAPI_communication_failure_t *communication_failure);
OpenAPI_communication_failure_t *OpenAPI_communication_failure_parseFromJSON(cJSON *communication_failureJSON);
cJSON *OpenAPI_communication_failure_convertToJSON(OpenAPI_communication_failure_t *communication_failure);
OpenAPI_communication_failure_t *OpenAPI_communication_failure_copy(OpenAPI_communication_failure_t *dst, OpenAPI_communication_failure_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_communication_failure_H_ */

