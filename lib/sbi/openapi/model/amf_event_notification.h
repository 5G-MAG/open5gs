/*
 * amf_event_notification.h
 *
 * Data within a AMF Event Notification request
 */

#ifndef _OpenAPI_amf_event_notification_H_
#define _OpenAPI_amf_event_notification_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_amf_event_notification_s OpenAPI_amf_event_notification_t;
#include "amf_event_report.h"
#include "amf_event_subs_sync_info.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_amf_event_notification_s {
    char *notify_correlation_id;
    char *subs_change_notify_correlation_id;
    OpenAPI_list_t *report_list;
    struct OpenAPI_amf_event_subs_sync_info_s *event_subs_sync_info;
    char *amf_id;
};

OpenAPI_amf_event_notification_t *OpenAPI_amf_event_notification_create(
    char *notify_correlation_id,
    char *subs_change_notify_correlation_id,
    OpenAPI_list_t *report_list,
    OpenAPI_amf_event_subs_sync_info_t *event_subs_sync_info,
    char *amf_id
);
void OpenAPI_amf_event_notification_free(OpenAPI_amf_event_notification_t *amf_event_notification);
OpenAPI_amf_event_notification_t *OpenAPI_amf_event_notification_parseFromJSON(cJSON *amf_event_notificationJSON);
cJSON *OpenAPI_amf_event_notification_convertToJSON(OpenAPI_amf_event_notification_t *amf_event_notification);
OpenAPI_amf_event_notification_t *OpenAPI_amf_event_notification_copy(OpenAPI_amf_event_notification_t *dst, OpenAPI_amf_event_notification_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_amf_event_notification_H_ */

