/*
 * mbs_app_session_ctxt_patch.h
 *
 * Represents the modifications to an existing MBS Application Session Context resource. 
 */

#ifndef _OpenAPI_mbs_app_session_ctxt_patch_H_
#define _OpenAPI_mbs_app_session_ctxt_patch_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_mbs_app_session_ctxt_patch_s OpenAPI_mbs_app_session_ctxt_patch_t;
#include "mbs_service_info.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_mbs_app_session_ctxt_patch_s {
    struct OpenAPI_mbs_service_info_s *mbs_serv_info;
};

OpenAPI_mbs_app_session_ctxt_patch_t *OpenAPI_mbs_app_session_ctxt_patch_create(
    OpenAPI_mbs_service_info_t *mbs_serv_info
);
void OpenAPI_mbs_app_session_ctxt_patch_free(OpenAPI_mbs_app_session_ctxt_patch_t *mbs_app_session_ctxt_patch);
OpenAPI_mbs_app_session_ctxt_patch_t *OpenAPI_mbs_app_session_ctxt_patch_parseFromJSON(cJSON *mbs_app_session_ctxt_patchJSON);
cJSON *OpenAPI_mbs_app_session_ctxt_patch_convertToJSON(OpenAPI_mbs_app_session_ctxt_patch_t *mbs_app_session_ctxt_patch);
OpenAPI_mbs_app_session_ctxt_patch_t *OpenAPI_mbs_app_session_ctxt_patch_copy(OpenAPI_mbs_app_session_ctxt_patch_t *dst, OpenAPI_mbs_app_session_ctxt_patch_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_mbs_app_session_ctxt_patch_H_ */

