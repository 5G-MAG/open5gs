/*
 * mbsr_info.h
 *
 * MBSR Information (TS 29.572 V19.7.0 clause 6.1.6.2.44)
 */
#ifndef _OpenAPI_mbsr_info_H_
#define _OpenAPI_mbsr_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_mbsr_info_s OpenAPI_mbsr_info_t;
#include "ecgi.h"
#include "ncgi.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_mbsr_info_s {
    struct OpenAPI_ecgi_s *ecgi;
    struct OpenAPI_ncgi_s *ncgi;
};

OpenAPI_mbsr_info_t *OpenAPI_mbsr_info_create(
    OpenAPI_ecgi_t *ecgi,
    OpenAPI_ncgi_t *ncgi
);
void OpenAPI_mbsr_info_free(OpenAPI_mbsr_info_t *mbsr_info);
OpenAPI_mbsr_info_t *OpenAPI_mbsr_info_parseFromJSON(cJSON *mbsr_infoJSON);
cJSON *OpenAPI_mbsr_info_convertToJSON(OpenAPI_mbsr_info_t *mbsr_info);
OpenAPI_mbsr_info_t *OpenAPI_mbsr_info_copy(OpenAPI_mbsr_info_t *dst, OpenAPI_mbsr_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_mbsr_info_H_ */

