/*
 * pdu_session_information.h
 *
 * 
 */

#ifndef _OpenAPI_pdu_session_information_H_
#define _OpenAPI_pdu_session_information_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_pdu_session_information_s OpenAPI_pdu_session_information_t;
#include "model_5_g_multicast_service.h"
#include "network_slicing_info.h"
#include "pdu_address.h"
#include "pdu_session_type.h"
#include "plmn_id.h"
#include "rat_type.h"
#include "serving_network_function_id.h"
#include "ssc_mode.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_pdu_session_information_s {
    struct OpenAPI_network_slicing_info_s *network_slicing_info;
    int pdu_session_id;
    OpenAPI_pdu_session_type_e pdu_type;
    OpenAPI_ssc_mode_e ssc_mode;
    struct OpenAPI_plmn_id_s *h_plmn_id;
    struct OpenAPI_serving_network_function_id_s *serving_network_function_id;
    OpenAPI_rat_type_e rat_type;
    char *dnn_id;
    char *start_time;
    char *stop_time;
    struct OpenAPI_pdu_address_s *pdu_address;
    struct OpenAPI_model_5_g_multicast_service_s *_5_g_multicast_service;
};

OpenAPI_pdu_session_information_t *OpenAPI_pdu_session_information_create(
    OpenAPI_network_slicing_info_t *network_slicing_info,
    int pdu_session_id,
    OpenAPI_pdu_session_type_e pdu_type,
    OpenAPI_ssc_mode_e ssc_mode,
    OpenAPI_plmn_id_t *h_plmn_id,
    OpenAPI_serving_network_function_id_t *serving_network_function_id,
    OpenAPI_rat_type_e rat_type,
    char *dnn_id,
    char *start_time,
    char *stop_time,
    OpenAPI_pdu_address_t *pdu_address,
    OpenAPI_model_5_g_multicast_service_t *_5_g_multicast_service
);
void OpenAPI_pdu_session_information_free(OpenAPI_pdu_session_information_t *pdu_session_information);
OpenAPI_pdu_session_information_t *OpenAPI_pdu_session_information_parseFromJSON(cJSON *pdu_session_informationJSON);
cJSON *OpenAPI_pdu_session_information_convertToJSON(OpenAPI_pdu_session_information_t *pdu_session_information);
OpenAPI_pdu_session_information_t *OpenAPI_pdu_session_information_copy(OpenAPI_pdu_session_information_t *dst, OpenAPI_pdu_session_information_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_pdu_session_information_H_ */

