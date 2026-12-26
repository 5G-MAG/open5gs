/*
 * nf_signalling_info_per_time_window.h
 *
 * NF Signalling Information Per time window
 */

#ifndef _OpenAPI_nf_signalling_info_per_time_window_H_
#define _OpenAPI_nf_signalling_info_per_time_window_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_nf_signalling_info_per_time_window_s OpenAPI_nf_signalling_info_per_time_window_t;
#include "nf_signalling_info_per_service.h"
#include "time_window.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_nf_signalling_info_per_time_window_s {
    struct OpenAPI_time_window_s *tw;
    OpenAPI_list_t *nf_sig_info_per_service;
};

OpenAPI_nf_signalling_info_per_time_window_t *OpenAPI_nf_signalling_info_per_time_window_create(
    OpenAPI_time_window_t *tw,
    OpenAPI_list_t *nf_sig_info_per_service
);
void OpenAPI_nf_signalling_info_per_time_window_free(OpenAPI_nf_signalling_info_per_time_window_t *nf_signalling_info_per_time_window);
OpenAPI_nf_signalling_info_per_time_window_t *OpenAPI_nf_signalling_info_per_time_window_parseFromJSON(cJSON *nf_signalling_info_per_time_windowJSON);
cJSON *OpenAPI_nf_signalling_info_per_time_window_convertToJSON(OpenAPI_nf_signalling_info_per_time_window_t *nf_signalling_info_per_time_window);
OpenAPI_nf_signalling_info_per_time_window_t *OpenAPI_nf_signalling_info_per_time_window_copy(OpenAPI_nf_signalling_info_per_time_window_t *dst, OpenAPI_nf_signalling_info_per_time_window_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_nf_signalling_info_per_time_window_H_ */

