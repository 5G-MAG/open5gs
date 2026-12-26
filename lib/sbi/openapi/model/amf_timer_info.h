/*
 * amf_timer_info.h
 *
 * UE timer information.
 */

#ifndef _OpenAPI_amf_timer_info_H_
#define _OpenAPI_amf_timer_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_amf_timer_info_s OpenAPI_amf_timer_info_t;

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_amf_timer_info_s {
    char *amf_timer_type;
    bool is_timer_duration;
    int timer_duration;
};

OpenAPI_amf_timer_info_t *OpenAPI_amf_timer_info_create(
    char *amf_timer_type,
    bool is_timer_duration,
    int timer_duration
);
void OpenAPI_amf_timer_info_free(OpenAPI_amf_timer_info_t *amf_timer_info);
OpenAPI_amf_timer_info_t *OpenAPI_amf_timer_info_parseFromJSON(cJSON *amf_timer_infoJSON);
cJSON *OpenAPI_amf_timer_info_convertToJSON(OpenAPI_amf_timer_info_t *amf_timer_info);
OpenAPI_amf_timer_info_t *OpenAPI_amf_timer_info_copy(OpenAPI_amf_timer_info_t *dst, OpenAPI_amf_timer_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_amf_timer_info_H_ */

