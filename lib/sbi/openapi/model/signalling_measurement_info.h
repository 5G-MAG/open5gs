/*
 * signalling_measurement_info.h
 *
 * AMF Signalling Measurement Information
 */

#ifndef _OpenAPI_signalling_measurement_info_H_
#define _OpenAPI_signalling_measurement_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_signalling_measurement_info_s OpenAPI_signalling_measurement_info_t;
#include "nf_signalling_info.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_signalling_measurement_info_s {
    struct OpenAPI_nf_signalling_info_s *nf_signalling_info;
};

OpenAPI_signalling_measurement_info_t *OpenAPI_signalling_measurement_info_create(
    OpenAPI_nf_signalling_info_t *nf_signalling_info
);
void OpenAPI_signalling_measurement_info_free(OpenAPI_signalling_measurement_info_t *signalling_measurement_info);
OpenAPI_signalling_measurement_info_t *OpenAPI_signalling_measurement_info_parseFromJSON(cJSON *signalling_measurement_infoJSON);
cJSON *OpenAPI_signalling_measurement_info_convertToJSON(OpenAPI_signalling_measurement_info_t *signalling_measurement_info);
OpenAPI_signalling_measurement_info_t *OpenAPI_signalling_measurement_info_copy(OpenAPI_signalling_measurement_info_t *dst, OpenAPI_signalling_measurement_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_signalling_measurement_info_H_ */

