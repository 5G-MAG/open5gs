/*
 * ueid_ext.h
 *
 * UE Identity
 */

#ifndef _OpenAPI_ueid_ext_H_
#define _OpenAPI_ueid_ext_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_ueid_ext_s OpenAPI_ueid_ext_t;
#include "ue_up_positioning_capabilities.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_ueid_ext_s {
    char *supi;
    char *gpsi;
    char *ue_pos_cap;
    OpenAPI_list_t *ue_up_pos_cap;
};

OpenAPI_ueid_ext_t *OpenAPI_ueid_ext_create(
    char *supi,
    char *gpsi,
    char *ue_pos_cap,
    OpenAPI_list_t *ue_up_pos_cap
);
void OpenAPI_ueid_ext_free(OpenAPI_ueid_ext_t *ueid_ext);
OpenAPI_ueid_ext_t *OpenAPI_ueid_ext_parseFromJSON(cJSON *ueid_extJSON);
cJSON *OpenAPI_ueid_ext_convertToJSON(OpenAPI_ueid_ext_t *ueid_ext);
OpenAPI_ueid_ext_t *OpenAPI_ueid_ext_copy(OpenAPI_ueid_ext_t *dst, OpenAPI_ueid_ext_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_ueid_ext_H_ */

