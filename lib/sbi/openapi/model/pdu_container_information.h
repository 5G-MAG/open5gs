/*
 * pdu_container_information.h
 *
 * 
 */

#ifndef _OpenAPI_pdu_container_information_H_
#define _OpenAPI_pdu_container_information_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_pdu_container_information_s OpenAPI_pdu_container_information_t;
#include "mbs_delivery_method.h"
#include "mbs_session_id.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_pdu_container_information_s {
    bool is_m_bs_session_id_null;
    struct OpenAPI_mbs_session_id_s *m_bs_session_id;
    OpenAPI_mbs_delivery_method_e m_bs_delivery_method;
};

OpenAPI_pdu_container_information_t *OpenAPI_pdu_container_information_create(
    bool is_m_bs_session_id_null,
    OpenAPI_mbs_session_id_t *m_bs_session_id,
    OpenAPI_mbs_delivery_method_e m_bs_delivery_method
);
void OpenAPI_pdu_container_information_free(OpenAPI_pdu_container_information_t *pdu_container_information);
OpenAPI_pdu_container_information_t *OpenAPI_pdu_container_information_parseFromJSON(cJSON *pdu_container_informationJSON);
cJSON *OpenAPI_pdu_container_information_convertToJSON(OpenAPI_pdu_container_information_t *pdu_container_information);
OpenAPI_pdu_container_information_t *OpenAPI_pdu_container_information_copy(OpenAPI_pdu_container_information_t *dst, OpenAPI_pdu_container_information_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_pdu_container_information_H_ */

