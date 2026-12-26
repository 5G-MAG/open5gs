/*
 * nf_heartbeat_info.h
 *
 * NF heart beat information.
 */

#ifndef _OpenAPI_nf_heartbeat_info_H_
#define _OpenAPI_nf_heartbeat_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_nf_heartbeat_info_s OpenAPI_nf_heartbeat_info_t;

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_nf_heartbeat_info_s {
    bool is_num_of_retrans;
    int num_of_retrans;
    bool is_hb_intvl;
    int hb_intvl;
};

OpenAPI_nf_heartbeat_info_t *OpenAPI_nf_heartbeat_info_create(
    bool is_num_of_retrans,
    int num_of_retrans,
    bool is_hb_intvl,
    int hb_intvl
);
void OpenAPI_nf_heartbeat_info_free(OpenAPI_nf_heartbeat_info_t *nf_heartbeat_info);
OpenAPI_nf_heartbeat_info_t *OpenAPI_nf_heartbeat_info_parseFromJSON(cJSON *nf_heartbeat_infoJSON);
cJSON *OpenAPI_nf_heartbeat_info_convertToJSON(OpenAPI_nf_heartbeat_info_t *nf_heartbeat_info);
OpenAPI_nf_heartbeat_info_t *OpenAPI_nf_heartbeat_info_copy(OpenAPI_nf_heartbeat_info_t *dst, OpenAPI_nf_heartbeat_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_nf_heartbeat_info_H_ */

