/*
 * amf_created_event_subscription.h
 *
 * Data within a create AMF event subscription response
 */

#ifndef _OpenAPI_amf_created_event_subscription_H_
#define _OpenAPI_amf_created_event_subscription_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_amf_created_event_subscription_s OpenAPI_amf_created_event_subscription_t;
#include "amf_event_report.h"
#include "amf_event_subscription.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_amf_created_event_subscription_s {
    struct OpenAPI_amf_event_subscription_s *subscription;
    char *subscription_id;
    OpenAPI_list_t *report_list;
    char *supported_features;
};

OpenAPI_amf_created_event_subscription_t *OpenAPI_amf_created_event_subscription_create(
    OpenAPI_amf_event_subscription_t *subscription,
    char *subscription_id,
    OpenAPI_list_t *report_list,
    char *supported_features
);
void OpenAPI_amf_created_event_subscription_free(OpenAPI_amf_created_event_subscription_t *amf_created_event_subscription);
OpenAPI_amf_created_event_subscription_t *OpenAPI_amf_created_event_subscription_parseFromJSON(cJSON *amf_created_event_subscriptionJSON);
cJSON *OpenAPI_amf_created_event_subscription_convertToJSON(OpenAPI_amf_created_event_subscription_t *amf_created_event_subscription);
OpenAPI_amf_created_event_subscription_t *OpenAPI_amf_created_event_subscription_copy(OpenAPI_amf_created_event_subscription_t *dst, OpenAPI_amf_created_event_subscription_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_amf_created_event_subscription_H_ */

