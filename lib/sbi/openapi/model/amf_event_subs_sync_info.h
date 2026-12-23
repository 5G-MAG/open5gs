/*
 * amf_event_subs_sync_info.h
 *
 * AMF Event Subscriptions Information for synchronization
 */

#ifndef _OpenAPI_amf_event_subs_sync_info_H_
#define _OpenAPI_amf_event_subs_sync_info_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_amf_event_subs_sync_info_s OpenAPI_amf_event_subs_sync_info_t;
#include "amf_event_subscription_info.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_amf_event_subs_sync_info_s {
    OpenAPI_list_t *subscription_list;
};

OpenAPI_amf_event_subs_sync_info_t *OpenAPI_amf_event_subs_sync_info_create(
    OpenAPI_list_t *subscription_list
);
void OpenAPI_amf_event_subs_sync_info_free(OpenAPI_amf_event_subs_sync_info_t *amf_event_subs_sync_info);
OpenAPI_amf_event_subs_sync_info_t *OpenAPI_amf_event_subs_sync_info_parseFromJSON(cJSON *amf_event_subs_sync_infoJSON);
cJSON *OpenAPI_amf_event_subs_sync_info_convertToJSON(OpenAPI_amf_event_subs_sync_info_t *amf_event_subs_sync_info);
OpenAPI_amf_event_subs_sync_info_t *OpenAPI_amf_event_subs_sync_info_copy(OpenAPI_amf_event_subs_sync_info_t *dst, OpenAPI_amf_event_subs_sync_info_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_amf_event_subs_sync_info_H_ */

