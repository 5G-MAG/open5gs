/*
 * nf_signalling_info_per_service.h
 *
 * NF signalling information per service.
 */

#ifndef _OpenAPI_nf_signalling_info_per_service_H_
#define _OpenAPI_nf_signalling_info_per_service_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_nf_signalling_info_per_service_s OpenAPI_nf_signalling_info_per_service_t;
#include "service_name.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_nf_signalling_info_per_service_s {
    char *nf_service_instance_id;
    OpenAPI_service_name_e service_name;
    bool is_avg_proc_time;
    float avg_proc_time;
    bool is_num_of_req;
    int num_of_req;
    bool is_num_of_req_unresp;
    int num_of_req_unresp;
    bool is_num_of_req_reject;
    int num_of_req_reject;
    bool is_num_of_red_messages;
    int num_of_red_messages;
    bool is_num_of_posterior_req;
    int num_of_posterior_req;
};

OpenAPI_nf_signalling_info_per_service_t *OpenAPI_nf_signalling_info_per_service_create(
    char *nf_service_instance_id,
    OpenAPI_service_name_e service_name,
    bool is_avg_proc_time,
    float avg_proc_time,
    bool is_num_of_req,
    int num_of_req,
    bool is_num_of_req_unresp,
    int num_of_req_unresp,
    bool is_num_of_req_reject,
    int num_of_req_reject,
    bool is_num_of_red_messages,
    int num_of_red_messages,
    bool is_num_of_posterior_req,
    int num_of_posterior_req
);
void OpenAPI_nf_signalling_info_per_service_free(OpenAPI_nf_signalling_info_per_service_t *nf_signalling_info_per_service);
OpenAPI_nf_signalling_info_per_service_t *OpenAPI_nf_signalling_info_per_service_parseFromJSON(cJSON *nf_signalling_info_per_serviceJSON);
cJSON *OpenAPI_nf_signalling_info_per_service_convertToJSON(OpenAPI_nf_signalling_info_per_service_t *nf_signalling_info_per_service);
OpenAPI_nf_signalling_info_per_service_t *OpenAPI_nf_signalling_info_per_service_copy(OpenAPI_nf_signalling_info_per_service_t *dst, OpenAPI_nf_signalling_info_per_service_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_nf_signalling_info_per_service_H_ */

