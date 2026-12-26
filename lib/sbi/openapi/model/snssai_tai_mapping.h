/*
 * snssai_tai_mapping.h
 *
 * List of restricted or unrestricted S-NSSAIs per TAI(s)
 */

#ifndef _OpenAPI_snssai_tai_mapping_H_
#define _OpenAPI_snssai_tai_mapping_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_snssai_tai_mapping_s OpenAPI_snssai_tai_mapping_t;
#include "access_type.h"
#include "supported_snssai.h"
#include "target_area.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_snssai_tai_mapping_s {
    struct OpenAPI_target_area_s *reporting_area;
    OpenAPI_list_t *access_type_list;
    OpenAPI_list_t *supported_snssai_list;
};

OpenAPI_snssai_tai_mapping_t *OpenAPI_snssai_tai_mapping_create(
    OpenAPI_target_area_t *reporting_area,
    OpenAPI_list_t *access_type_list,
    OpenAPI_list_t *supported_snssai_list
);
void OpenAPI_snssai_tai_mapping_free(OpenAPI_snssai_tai_mapping_t *snssai_tai_mapping);
OpenAPI_snssai_tai_mapping_t *OpenAPI_snssai_tai_mapping_parseFromJSON(cJSON *snssai_tai_mappingJSON);
cJSON *OpenAPI_snssai_tai_mapping_convertToJSON(OpenAPI_snssai_tai_mapping_t *snssai_tai_mapping);
OpenAPI_snssai_tai_mapping_t *OpenAPI_snssai_tai_mapping_copy(OpenAPI_snssai_tai_mapping_t *dst, OpenAPI_snssai_tai_mapping_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_snssai_tai_mapping_H_ */

