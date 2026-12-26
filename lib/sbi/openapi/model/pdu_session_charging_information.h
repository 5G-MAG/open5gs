/*
 * pdu_session_charging_information.h
 *
 * 
 */

#ifndef _OpenAPI_pdu_session_charging_information_H_
#define _OpenAPI_pdu_session_charging_information_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_pdu_session_charging_information_s OpenAPI_pdu_session_charging_information_t;
#include "pdu_session_information.h"
#include "user_information.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_pdu_session_charging_information_s {
    bool is_charging_id;
    int charging_id;
    struct OpenAPI_user_information_s *user_information;
    struct OpenAPI_pdu_session_information_s *pdu_session_information;
};

OpenAPI_pdu_session_charging_information_t *OpenAPI_pdu_session_charging_information_create(
    bool is_charging_id,
    int charging_id,
    OpenAPI_user_information_t *user_information,
    OpenAPI_pdu_session_information_t *pdu_session_information
);
void OpenAPI_pdu_session_charging_information_free(OpenAPI_pdu_session_charging_information_t *pdu_session_charging_information);
OpenAPI_pdu_session_charging_information_t *OpenAPI_pdu_session_charging_information_parseFromJSON(cJSON *pdu_session_charging_informationJSON);
cJSON *OpenAPI_pdu_session_charging_information_convertToJSON(OpenAPI_pdu_session_charging_information_t *pdu_session_charging_information);
OpenAPI_pdu_session_charging_information_t *OpenAPI_pdu_session_charging_information_copy(OpenAPI_pdu_session_charging_information_t *dst, OpenAPI_pdu_session_charging_information_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_pdu_session_charging_information_H_ */

