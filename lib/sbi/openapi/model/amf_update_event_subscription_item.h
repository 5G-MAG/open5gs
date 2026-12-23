/*
 * amf_update_event_subscription_item.h
 *
 * Document describing the modification(s) to an AMF Event Subscription
 */

#ifndef _OpenAPI_amf_update_event_subscription_item_H_
#define _OpenAPI_amf_update_event_subscription_item_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_amf_update_event_subscription_item_s OpenAPI_amf_update_event_subscription_item_t;
#include "any_type.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { OpenAPI_amf_update_event_subscription_item_OP_NULL = 0, OpenAPI_amf_update_event_subscription_item_OP_add, OpenAPI_amf_update_event_subscription_item_OP__remove, OpenAPI_amf_update_event_subscription_item_OP_replace } OpenAPI_amf_update_event_subscription_item_op_e;

char* OpenAPI_amf_update_event_subscription_item_op_ToString(OpenAPI_amf_update_event_subscription_item_op_e op);

OpenAPI_amf_update_event_subscription_item_op_e OpenAPI_amf_update_event_subscription_item_op_FromString(char* op);
struct OpenAPI_amf_update_event_subscription_item_s {
    OpenAPI_amf_update_event_subscription_item_op_e op;
    char *path;
    bool is_value_null;
    OpenAPI_any_type_t *value;
};

OpenAPI_amf_update_event_subscription_item_t *OpenAPI_amf_update_event_subscription_item_create(
    OpenAPI_amf_update_event_subscription_item_op_e op,
    char *path,
    bool is_value_null,
    OpenAPI_any_type_t *value
);
void OpenAPI_amf_update_event_subscription_item_free(OpenAPI_amf_update_event_subscription_item_t *amf_update_event_subscription_item);
OpenAPI_amf_update_event_subscription_item_t *OpenAPI_amf_update_event_subscription_item_parseFromJSON(cJSON *amf_update_event_subscription_itemJSON);
cJSON *OpenAPI_amf_update_event_subscription_item_convertToJSON(OpenAPI_amf_update_event_subscription_item_t *amf_update_event_subscription_item);
OpenAPI_amf_update_event_subscription_item_t *OpenAPI_amf_update_event_subscription_item_copy(OpenAPI_amf_update_event_subscription_item_t *dst, OpenAPI_amf_update_event_subscription_item_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_amf_update_event_subscription_item_H_ */

