/*
 * used_unit_container.h
 *
 * 
 */

#ifndef _OpenAPI_used_unit_container_H_
#define _OpenAPI_used_unit_container_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_used_unit_container_s OpenAPI_used_unit_container_t;
#include "mbs_container_information.h"
#include "pdu_container_information.h"
#include "quota_management_indicator.h"
#include "trigger.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_used_unit_container_s {
    OpenAPI_quota_management_indicator_e quota_management_indicator;
    OpenAPI_list_t *triggers;
    char *trigger_timestamp;
    bool is_time;
    int time;
    bool is_downlink_volume;
    long downlink_volume;
    int local_sequence_number;
    struct OpenAPI_pdu_container_information_s *p_du_container_information;
    struct OpenAPI_mbs_container_information_s *m_bs_container_information;
};

OpenAPI_used_unit_container_t *OpenAPI_used_unit_container_create(
    OpenAPI_quota_management_indicator_e quota_management_indicator,
    OpenAPI_list_t *triggers,
    char *trigger_timestamp,
    bool is_time,
    int time,
    bool is_downlink_volume,
    long downlink_volume,
    int local_sequence_number,
    OpenAPI_pdu_container_information_t *p_du_container_information,
    OpenAPI_mbs_container_information_t *m_bs_container_information
);
void OpenAPI_used_unit_container_free(OpenAPI_used_unit_container_t *used_unit_container);
OpenAPI_used_unit_container_t *OpenAPI_used_unit_container_parseFromJSON(cJSON *used_unit_containerJSON);
cJSON *OpenAPI_used_unit_container_convertToJSON(OpenAPI_used_unit_container_t *used_unit_container);
OpenAPI_used_unit_container_t *OpenAPI_used_unit_container_copy(OpenAPI_used_unit_container_t *dst, OpenAPI_used_unit_container_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_used_unit_container_H_ */

