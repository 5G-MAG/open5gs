/*
 * amf_create_event_subscription.h
 *
 * Data within a create AMF event subscription request
 */

#ifndef _OpenAPI_amf_create_event_subscription_H_
#define _OpenAPI_amf_create_event_subscription_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_amf_create_event_subscription_s OpenAPI_amf_create_event_subscription_t;
#include "amf_event_subscription.h"
#include "guami.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_amf_create_event_subscription_s {
    struct OpenAPI_amf_event_subscription_s *subscription;
    char *supported_features;
    struct OpenAPI_guami_s *old_guami;
    bool is_udr_restart_ind;
    int udr_restart_ind;
};

OpenAPI_amf_create_event_subscription_t *OpenAPI_amf_create_event_subscription_create(
    OpenAPI_amf_event_subscription_t *subscription,
    char *supported_features,
    OpenAPI_guami_t *old_guami,
    bool is_udr_restart_ind,
    int udr_restart_ind
);
void OpenAPI_amf_create_event_subscription_free(OpenAPI_amf_create_event_subscription_t *amf_create_event_subscription);
OpenAPI_amf_create_event_subscription_t *OpenAPI_amf_create_event_subscription_parseFromJSON(cJSON *amf_create_event_subscriptionJSON);
cJSON *OpenAPI_amf_create_event_subscription_convertToJSON(OpenAPI_amf_create_event_subscription_t *amf_create_event_subscription);
OpenAPI_amf_create_event_subscription_t *OpenAPI_amf_create_event_subscription_copy(OpenAPI_amf_create_event_subscription_t *dst, OpenAPI_amf_create_event_subscription_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_amf_create_event_subscription_H_ */

