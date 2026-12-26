/*
 * supported_snssai.h
 *
 * Supported S-NSSAIs
 */

#ifndef _OpenAPI_supported_snssai_H_
#define _OpenAPI_supported_snssai_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_supported_snssai_s OpenAPI_supported_snssai_t;
#include "ext_snssai.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_supported_snssai_s {
    struct OpenAPI_ext_snssai_s *s_nssai;
    bool is_restriction_ind;
    int restriction_ind;
};

OpenAPI_supported_snssai_t *OpenAPI_supported_snssai_create(
    OpenAPI_ext_snssai_t *s_nssai,
    bool is_restriction_ind,
    int restriction_ind
);
void OpenAPI_supported_snssai_free(OpenAPI_supported_snssai_t *supported_snssai);
OpenAPI_supported_snssai_t *OpenAPI_supported_snssai_parseFromJSON(cJSON *supported_snssaiJSON);
cJSON *OpenAPI_supported_snssai_convertToJSON(OpenAPI_supported_snssai_t *supported_snssai);
OpenAPI_supported_snssai_t *OpenAPI_supported_snssai_copy(OpenAPI_supported_snssai_t *dst, OpenAPI_supported_snssai_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_supported_snssai_H_ */

