/*
 * multiple_unit_usage.h
 *
 * 
 */

#ifndef _OpenAPI_multiple_unit_usage_H_
#define _OpenAPI_multiple_unit_usage_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_multiple_unit_usage_s OpenAPI_multiple_unit_usage_t;
#include "requested_unit.h"
#include "used_unit_container.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_multiple_unit_usage_s {
    long rating_group;
    struct OpenAPI_requested_unit_s *requested_unit;
    OpenAPI_list_t *used_unit_container;
    char *m_bupfid;
};

OpenAPI_multiple_unit_usage_t *OpenAPI_multiple_unit_usage_create(
    long rating_group,
    OpenAPI_requested_unit_t *requested_unit,
    OpenAPI_list_t *used_unit_container,
    char *m_bupfid
);
void OpenAPI_multiple_unit_usage_free(OpenAPI_multiple_unit_usage_t *multiple_unit_usage);
OpenAPI_multiple_unit_usage_t *OpenAPI_multiple_unit_usage_parseFromJSON(cJSON *multiple_unit_usageJSON);
cJSON *OpenAPI_multiple_unit_usage_convertToJSON(OpenAPI_multiple_unit_usage_t *multiple_unit_usage);
OpenAPI_multiple_unit_usage_t *OpenAPI_multiple_unit_usage_copy(OpenAPI_multiple_unit_usage_t *dst, OpenAPI_multiple_unit_usage_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_multiple_unit_usage_H_ */

