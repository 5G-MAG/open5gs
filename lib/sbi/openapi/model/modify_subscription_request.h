/*
 * modify_subscription_request.h
 *
 * 
 */

#ifndef _OpenAPI_modify_subscription_request_H_
#define _OpenAPI_modify_subscription_request_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_modify_subscription_request_s OpenAPI_modify_subscription_request_t;
#include "amf_update_event_option_item.h"
#include "amf_update_event_subscription_item.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_modify_subscription_request_s {
    OpenAPI_list_t *amf_update_event_subscription_item_list;
    OpenAPI_list_t *amf_update_event_option_item_list;
};

OpenAPI_modify_subscription_request_t *OpenAPI_modify_subscription_request_create(
    OpenAPI_list_t *amf_update_event_subscription_item_list,
    OpenAPI_list_t *amf_update_event_option_item_list
);
void OpenAPI_modify_subscription_request_free(OpenAPI_modify_subscription_request_t *modify_subscription_request);
OpenAPI_modify_subscription_request_t *OpenAPI_modify_subscription_request_parseFromJSON(cJSON *modify_subscription_requestJSON);
cJSON *OpenAPI_modify_subscription_request_convertToJSON(OpenAPI_modify_subscription_request_t *modify_subscription_request);
OpenAPI_modify_subscription_request_t *OpenAPI_modify_subscription_request_copy(OpenAPI_modify_subscription_request_t *dst, OpenAPI_modify_subscription_request_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_modify_subscription_request_H_ */

