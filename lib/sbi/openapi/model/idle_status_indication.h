/*
 * idle_status_indication.h
 *
 * Represents the idle status indication.
 */

#ifndef _OpenAPI_idle_status_indication_H_
#define _OpenAPI_idle_status_indication_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_idle_status_indication_s OpenAPI_idle_status_indication_t;

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_idle_status_indication_s {
    char *time_stamp;
    bool is_active_time;
    int active_time;
    bool is_subs_reg_timer;
    int subs_reg_timer;
    bool is_edrx_cycle_length;
    int edrx_cycle_length;
    bool is_suggested_num_of_dl_packets;
    int suggested_num_of_dl_packets;
};

OpenAPI_idle_status_indication_t *OpenAPI_idle_status_indication_create(
    char *time_stamp,
    bool is_active_time,
    int active_time,
    bool is_subs_reg_timer,
    int subs_reg_timer,
    bool is_edrx_cycle_length,
    int edrx_cycle_length,
    bool is_suggested_num_of_dl_packets,
    int suggested_num_of_dl_packets
);
void OpenAPI_idle_status_indication_free(OpenAPI_idle_status_indication_t *idle_status_indication);
OpenAPI_idle_status_indication_t *OpenAPI_idle_status_indication_parseFromJSON(cJSON *idle_status_indicationJSON);
cJSON *OpenAPI_idle_status_indication_convertToJSON(OpenAPI_idle_status_indication_t *idle_status_indication);
OpenAPI_idle_status_indication_t *OpenAPI_idle_status_indication_copy(OpenAPI_idle_status_indication_t *dst, OpenAPI_idle_status_indication_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_idle_status_indication_H_ */

