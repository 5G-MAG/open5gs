/*
 * nf_signalling_info.h
 *
 * NF Signalling Information
 */

#ifndef _OpenAPI_nf_signalling_info_H_
#define _OpenAPI_nf_signalling_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_nf_signalling_info_s OpenAPI_nf_signalling_info_t;
#include "nf_heartbeat_info.h"
#include "nf_signalling_info_per_time_window.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_nf_signalling_info_s {
    char *nf_instance_id;
    OpenAPI_list_t *nf_sig_info_per_wndw;
    struct OpenAPI_nf_heartbeat_info_s *nf_heartbeat_info;
    bool is_unexp_status_ind;
    int unexp_status_ind;
};

OpenAPI_nf_signalling_info_t *OpenAPI_nf_signalling_info_create(
    char *nf_instance_id,
    OpenAPI_list_t *nf_sig_info_per_wndw,
    OpenAPI_nf_heartbeat_info_t *nf_heartbeat_info,
    bool is_unexp_status_ind,
    int unexp_status_ind
);
void OpenAPI_nf_signalling_info_free(OpenAPI_nf_signalling_info_t *nf_signalling_info);
OpenAPI_nf_signalling_info_t *OpenAPI_nf_signalling_info_parseFromJSON(cJSON *nf_signalling_infoJSON);
cJSON *OpenAPI_nf_signalling_info_convertToJSON(OpenAPI_nf_signalling_info_t *nf_signalling_info);
OpenAPI_nf_signalling_info_t *OpenAPI_nf_signalling_info_copy(OpenAPI_nf_signalling_info_t *dst, OpenAPI_nf_signalling_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_nf_signalling_info_H_ */

