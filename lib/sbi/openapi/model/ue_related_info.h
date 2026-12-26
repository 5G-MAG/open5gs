/*
 * ue_related_info.h
 *
 * UE related signalling information
 */

#ifndef _OpenAPI_ue_related_info_H_
#define _OpenAPI_ue_related_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_ue_related_info_s OpenAPI_ue_related_info_t;
#include "amf_timer_info.h"
#include "ue_signalling_info.h"
#include "ue_state_info.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_ue_related_info_s {
    char *supi;
    char *gpsi;
    char *pei;
    OpenAPI_list_t *ue_signalling_info_list;
    OpenAPI_list_t *ue_state_info_list;
    OpenAPI_list_t *timer_info_list;
};

OpenAPI_ue_related_info_t *OpenAPI_ue_related_info_create(
    char *supi,
    char *gpsi,
    char *pei,
    OpenAPI_list_t *ue_signalling_info_list,
    OpenAPI_list_t *ue_state_info_list,
    OpenAPI_list_t *timer_info_list
);
void OpenAPI_ue_related_info_free(OpenAPI_ue_related_info_t *ue_related_info);
OpenAPI_ue_related_info_t *OpenAPI_ue_related_info_parseFromJSON(cJSON *ue_related_infoJSON);
cJSON *OpenAPI_ue_related_info_convertToJSON(OpenAPI_ue_related_info_t *ue_related_info);
OpenAPI_ue_related_info_t *OpenAPI_ue_related_info_copy(OpenAPI_ue_related_info_t *dst, OpenAPI_ue_related_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_ue_related_info_H_ */

