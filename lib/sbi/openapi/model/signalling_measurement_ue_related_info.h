/*
 * signalling_measurement_ue_related_info.h
 *
 * AMF Signalling Measurement for UE-related information
 */

#ifndef _OpenAPI_signalling_measurement_ue_related_info_H_
#define _OpenAPI_signalling_measurement_ue_related_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_signalling_measurement_ue_related_info_s OpenAPI_signalling_measurement_ue_related_info_t;
#include "ue_related_info.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_signalling_measurement_ue_related_info_s {
    OpenAPI_list_t *ue_related_info_list;
};

OpenAPI_signalling_measurement_ue_related_info_t *OpenAPI_signalling_measurement_ue_related_info_create(
    OpenAPI_list_t *ue_related_info_list
);
void OpenAPI_signalling_measurement_ue_related_info_free(OpenAPI_signalling_measurement_ue_related_info_t *signalling_measurement_ue_related_info);
OpenAPI_signalling_measurement_ue_related_info_t *OpenAPI_signalling_measurement_ue_related_info_parseFromJSON(cJSON *signalling_measurement_ue_related_infoJSON);
cJSON *OpenAPI_signalling_measurement_ue_related_info_convertToJSON(OpenAPI_signalling_measurement_ue_related_info_t *signalling_measurement_ue_related_info);
OpenAPI_signalling_measurement_ue_related_info_t *OpenAPI_signalling_measurement_ue_related_info_copy(OpenAPI_signalling_measurement_ue_related_info_t *dst, OpenAPI_signalling_measurement_ue_related_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_signalling_measurement_ue_related_info_H_ */

