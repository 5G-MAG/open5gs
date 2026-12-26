/*
 * amf_event_state.h
 *
 * Represents the state of a subscribed event
 */

#ifndef _OpenAPI_amf_event_state_H_
#define _OpenAPI_amf_event_state_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_amf_event_state_s OpenAPI_amf_event_state_t;

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_amf_event_state_s {
    int active;
    bool is_remain_reports;
    int remain_reports;
    bool is_remain_duration;
    int remain_duration;
};

OpenAPI_amf_event_state_t *OpenAPI_amf_event_state_create(
    int active,
    bool is_remain_reports,
    int remain_reports,
    bool is_remain_duration,
    int remain_duration
);
void OpenAPI_amf_event_state_free(OpenAPI_amf_event_state_t *amf_event_state);
OpenAPI_amf_event_state_t *OpenAPI_amf_event_state_parseFromJSON(cJSON *amf_event_stateJSON);
cJSON *OpenAPI_amf_event_state_convertToJSON(OpenAPI_amf_event_state_t *amf_event_state);
OpenAPI_amf_event_state_t *OpenAPI_amf_event_state_copy(OpenAPI_amf_event_state_t *dst, OpenAPI_amf_event_state_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_amf_event_state_H_ */

