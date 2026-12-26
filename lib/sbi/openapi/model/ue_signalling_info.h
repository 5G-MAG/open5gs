/*
 * ue_signalling_info.h
 *
 * statistics related to signalling messages received from the UE or RAN
 */

#ifndef _OpenAPI_ue_signalling_info_H_
#define _OpenAPI_ue_signalling_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_ue_signalling_info_s OpenAPI_ue_signalling_info_t;
#include "ue_signalling_failure_reason.h"
#include "ue_signalling_type.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_ue_signalling_info_s {
    OpenAPI_ue_signalling_type_e ue_signalling_type;
    bool is_num_of_req;
    int num_of_req;
    bool is_avg_resp_time;
    int avg_resp_time;
    bool is_num_of_req_unresp;
    int num_of_req_unresp;
    bool is_num_of_req_reject;
    int num_of_req_reject;
    bool is_num_of_posterior_req;
    int num_of_posterior_req;
    OpenAPI_ue_signalling_failure_reason_e reason_of_failure;
};

OpenAPI_ue_signalling_info_t *OpenAPI_ue_signalling_info_create(
    OpenAPI_ue_signalling_type_e ue_signalling_type,
    bool is_num_of_req,
    int num_of_req,
    bool is_avg_resp_time,
    int avg_resp_time,
    bool is_num_of_req_unresp,
    int num_of_req_unresp,
    bool is_num_of_req_reject,
    int num_of_req_reject,
    bool is_num_of_posterior_req,
    int num_of_posterior_req,
    OpenAPI_ue_signalling_failure_reason_e reason_of_failure
);
void OpenAPI_ue_signalling_info_free(OpenAPI_ue_signalling_info_t *ue_signalling_info);
OpenAPI_ue_signalling_info_t *OpenAPI_ue_signalling_info_parseFromJSON(cJSON *ue_signalling_infoJSON);
cJSON *OpenAPI_ue_signalling_info_convertToJSON(OpenAPI_ue_signalling_info_t *ue_signalling_info);
OpenAPI_ue_signalling_info_t *OpenAPI_ue_signalling_info_copy(OpenAPI_ue_signalling_info_t *dst, OpenAPI_ue_signalling_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_ue_signalling_info_H_ */

