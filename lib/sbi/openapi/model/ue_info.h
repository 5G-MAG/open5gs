/*
 * ue_info.h
 *
 * list of UEs requested to be made reachable for the MBS Session
 */

#ifndef _OpenAPI_ue_info_H_
#define _OpenAPI_ue_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_ue_info_s OpenAPI_ue_info_t;

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_ue_info_s {
    OpenAPI_list_t *ue_list;
    bool is_pdu_session_id;
    int pdu_session_id;
};

OpenAPI_ue_info_t *OpenAPI_ue_info_create(
    OpenAPI_list_t *ue_list,
    bool is_pdu_session_id,
    int pdu_session_id
);
void OpenAPI_ue_info_free(OpenAPI_ue_info_t *ue_info);
OpenAPI_ue_info_t *OpenAPI_ue_info_parseFromJSON(cJSON *ue_infoJSON);
cJSON *OpenAPI_ue_info_convertToJSON(OpenAPI_ue_info_t *ue_info);
OpenAPI_ue_info_t *OpenAPI_ue_info_copy(OpenAPI_ue_info_t *dst, OpenAPI_ue_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_ue_info_H_ */

