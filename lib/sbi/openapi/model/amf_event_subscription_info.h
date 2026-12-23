/*
 * amf_event_subscription_info.h
 *
 * Individual AMF Event Subscription Information
 */

#ifndef _OpenAPI_amf_event_subscription_info_H_
#define _OpenAPI_amf_event_subscription_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_amf_event_subscription_info_s OpenAPI_amf_event_subscription_info_t;

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_amf_event_subscription_info_s {
    char *sub_id;
    char *notify_correlation_id;
    OpenAPI_list_t *ref_id_list;
    char *old_sub_id;
};

OpenAPI_amf_event_subscription_info_t *OpenAPI_amf_event_subscription_info_create(
    char *sub_id,
    char *notify_correlation_id,
    OpenAPI_list_t *ref_id_list,
    char *old_sub_id
);
void OpenAPI_amf_event_subscription_info_free(OpenAPI_amf_event_subscription_info_t *amf_event_subscription_info);
OpenAPI_amf_event_subscription_info_t *OpenAPI_amf_event_subscription_info_parseFromJSON(cJSON *amf_event_subscription_infoJSON);
cJSON *OpenAPI_amf_event_subscription_info_convertToJSON(OpenAPI_amf_event_subscription_info_t *amf_event_subscription_info);
OpenAPI_amf_event_subscription_info_t *OpenAPI_amf_event_subscription_info_copy(OpenAPI_amf_event_subscription_info_t *dst, OpenAPI_amf_event_subscription_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_amf_event_subscription_info_H_ */

