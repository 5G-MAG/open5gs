/*
 * amf_event_report.h
 *
 * Represents a report triggered by a subscribed event type
 */

#ifndef _OpenAPI_amf_event_report_H_
#define _OpenAPI_amf_event_report_H_

#include <string.h>
#include "../external/cJSON.h"
#include "../include/list.h"
#include "../include/keyValuePair.h"
#include "../include/binary.h"
typedef struct OpenAPI_amf_event_report_s OpenAPI_amf_event_report_t;
#include "access_type.h"
#include "amf_event_area.h"
#include "amf_event_state.h"
#include "amf_event_type.h"
#include "cm_info.h"
#include "communication_failure.h"
#include "idle_status_indication.h"
#include "loss_of_connectivity_reason.h"
#include "mm_transaction_location_report_item.h"
#include "mm_transaction_slice_report_item.h"
#include "model_5_gs_user_state_info.h"
#include "rm_info.h"
#include "signalling_measurement_info.h"
#include "signalling_measurement_ue_related_info.h"
#include "snssai_tai_mapping.h"
#include "sub_termination_reason.h"
#include "tai.h"
#include "trajectory_report_reason.h"
#include "uav_alt_rpt_failure_cause.h"
#include "ue_access_behavior_report_item.h"
#include "ue_location_trends_report_item.h"
#include "ue_reachability.h"
#include "ue_up_positioning_capabilities.h"
#include "ueid_ext.h"
#include "user_location.h"

#ifdef __cplusplus
extern "C" {
#endif

struct OpenAPI_amf_event_report_s {
    OpenAPI_amf_event_type_e type;
    struct OpenAPI_amf_event_state_s *state;
    char *time_stamp;
    char *subscription_id;
    bool is_any_ue;
    int any_ue;
    char *supi;
    OpenAPI_list_t *area_list;
    bool is_ref_id;
    int ref_id;
    char *gpsi;
    char *pei;
    struct OpenAPI_user_location_s *location;
    struct OpenAPI_user_location_s *additional_location;
    char *timezone;
    OpenAPI_list_t *access_type_list;
    OpenAPI_list_t *rm_info_list;
    OpenAPI_list_t *cm_info_list;
    OpenAPI_ue_reachability_e reachability;
    struct OpenAPI_communication_failure_s *comm_failure;
    OpenAPI_loss_of_connectivity_reason_e loss_of_connect_reason;
    bool is_number_of_ues;
    int number_of_ues;
    OpenAPI_list_t *_5gs_user_state_list;
    char *type_code;
    bool is_registration_number;
    int registration_number;
    char *max_availability_time;
    OpenAPI_list_t *ue_id_ext;
    OpenAPI_list_t *snssai_tai_list;
    struct OpenAPI_idle_status_indication_s *idle_status_indication;
    OpenAPI_list_t *ue_access_behavior_trends;
    OpenAPI_list_t *ue_location_trends;
    OpenAPI_list_t *mm_trans_location_report_list;
    OpenAPI_list_t *mm_trans_slice_report_list;
    OpenAPI_sub_termination_reason_e term_reason;
    bool is_unavailability_period;
    int unavailability_period;
    OpenAPI_trajectory_report_reason_e traj_rep_reason;
    struct OpenAPI_tai_s *tai;
    bool is_altitude;
    double altitude;
    char *ue_pos_cap;
    OpenAPI_list_t *ue_up_pos_cap;
    struct OpenAPI_signalling_measurement_info_s *signalling_measurement_info;
    OpenAPI_uav_alt_rpt_failure_cause_e uav_alt_rpt_failure_ind;
    struct OpenAPI_signalling_measurement_ue_related_info_s *signalling_measurement_ue_related_info;
    char *expiry;
};

OpenAPI_amf_event_report_t *OpenAPI_amf_event_report_create(
    OpenAPI_amf_event_type_e type,
    OpenAPI_amf_event_state_t *state,
    char *time_stamp,
    char *subscription_id,
    bool is_any_ue,
    int any_ue,
    char *supi,
    OpenAPI_list_t *area_list,
    bool is_ref_id,
    int ref_id,
    char *gpsi,
    char *pei,
    OpenAPI_user_location_t *location,
    OpenAPI_user_location_t *additional_location,
    char *timezone,
    OpenAPI_list_t *access_type_list,
    OpenAPI_list_t *rm_info_list,
    OpenAPI_list_t *cm_info_list,
    OpenAPI_ue_reachability_e reachability,
    OpenAPI_communication_failure_t *comm_failure,
    OpenAPI_loss_of_connectivity_reason_e loss_of_connect_reason,
    bool is_number_of_ues,
    int number_of_ues,
    OpenAPI_list_t *_5gs_user_state_list,
    char *type_code,
    bool is_registration_number,
    int registration_number,
    char *max_availability_time,
    OpenAPI_list_t *ue_id_ext,
    OpenAPI_list_t *snssai_tai_list,
    OpenAPI_idle_status_indication_t *idle_status_indication,
    OpenAPI_list_t *ue_access_behavior_trends,
    OpenAPI_list_t *ue_location_trends,
    OpenAPI_list_t *mm_trans_location_report_list,
    OpenAPI_list_t *mm_trans_slice_report_list,
    OpenAPI_sub_termination_reason_e term_reason,
    bool is_unavailability_period,
    int unavailability_period,
    OpenAPI_trajectory_report_reason_e traj_rep_reason,
    OpenAPI_tai_t *tai,
    bool is_altitude,
    double altitude,
    char *ue_pos_cap,
    OpenAPI_list_t *ue_up_pos_cap,
    OpenAPI_signalling_measurement_info_t *signalling_measurement_info,
    OpenAPI_uav_alt_rpt_failure_cause_e uav_alt_rpt_failure_ind,
    OpenAPI_signalling_measurement_ue_related_info_t *signalling_measurement_ue_related_info,
    char *expiry
);
void OpenAPI_amf_event_report_free(OpenAPI_amf_event_report_t *amf_event_report);
OpenAPI_amf_event_report_t *OpenAPI_amf_event_report_parseFromJSON(cJSON *amf_event_reportJSON);
cJSON *OpenAPI_amf_event_report_convertToJSON(OpenAPI_amf_event_report_t *amf_event_report);
OpenAPI_amf_event_report_t *OpenAPI_amf_event_report_copy(OpenAPI_amf_event_report_t *dst, OpenAPI_amf_event_report_t *src);

#ifdef __cplusplus
}
#endif

#endif /* _OpenAPI_amf_event_report_H_ */

