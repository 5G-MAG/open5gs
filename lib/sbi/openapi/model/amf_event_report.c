
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "amf_event_report.h"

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
)
{
    OpenAPI_amf_event_report_t *amf_event_report_local_var = ogs_malloc(sizeof(OpenAPI_amf_event_report_t));
    ogs_assert(amf_event_report_local_var);

    amf_event_report_local_var->type = type;
    amf_event_report_local_var->state = state;
    amf_event_report_local_var->time_stamp = time_stamp;
    amf_event_report_local_var->subscription_id = subscription_id;
    amf_event_report_local_var->is_any_ue = is_any_ue;
    amf_event_report_local_var->any_ue = any_ue;
    amf_event_report_local_var->supi = supi;
    amf_event_report_local_var->area_list = area_list;
    amf_event_report_local_var->is_ref_id = is_ref_id;
    amf_event_report_local_var->ref_id = ref_id;
    amf_event_report_local_var->gpsi = gpsi;
    amf_event_report_local_var->pei = pei;
    amf_event_report_local_var->location = location;
    amf_event_report_local_var->additional_location = additional_location;
    amf_event_report_local_var->timezone = timezone;
    amf_event_report_local_var->access_type_list = access_type_list;
    amf_event_report_local_var->rm_info_list = rm_info_list;
    amf_event_report_local_var->cm_info_list = cm_info_list;
    amf_event_report_local_var->reachability = reachability;
    amf_event_report_local_var->comm_failure = comm_failure;
    amf_event_report_local_var->loss_of_connect_reason = loss_of_connect_reason;
    amf_event_report_local_var->is_number_of_ues = is_number_of_ues;
    amf_event_report_local_var->number_of_ues = number_of_ues;
    amf_event_report_local_var->_5gs_user_state_list = _5gs_user_state_list;
    amf_event_report_local_var->type_code = type_code;
    amf_event_report_local_var->is_registration_number = is_registration_number;
    amf_event_report_local_var->registration_number = registration_number;
    amf_event_report_local_var->max_availability_time = max_availability_time;
    amf_event_report_local_var->ue_id_ext = ue_id_ext;
    amf_event_report_local_var->snssai_tai_list = snssai_tai_list;
    amf_event_report_local_var->idle_status_indication = idle_status_indication;
    amf_event_report_local_var->ue_access_behavior_trends = ue_access_behavior_trends;
    amf_event_report_local_var->ue_location_trends = ue_location_trends;
    amf_event_report_local_var->mm_trans_location_report_list = mm_trans_location_report_list;
    amf_event_report_local_var->mm_trans_slice_report_list = mm_trans_slice_report_list;
    amf_event_report_local_var->term_reason = term_reason;
    amf_event_report_local_var->is_unavailability_period = is_unavailability_period;
    amf_event_report_local_var->unavailability_period = unavailability_period;
    amf_event_report_local_var->traj_rep_reason = traj_rep_reason;
    amf_event_report_local_var->tai = tai;
    amf_event_report_local_var->is_altitude = is_altitude;
    amf_event_report_local_var->altitude = altitude;
    amf_event_report_local_var->ue_pos_cap = ue_pos_cap;
    amf_event_report_local_var->ue_up_pos_cap = ue_up_pos_cap;
    amf_event_report_local_var->signalling_measurement_info = signalling_measurement_info;
    amf_event_report_local_var->uav_alt_rpt_failure_ind = uav_alt_rpt_failure_ind;
    amf_event_report_local_var->signalling_measurement_ue_related_info = signalling_measurement_ue_related_info;
    amf_event_report_local_var->expiry = expiry;

    return amf_event_report_local_var;
}

void OpenAPI_amf_event_report_free(OpenAPI_amf_event_report_t *amf_event_report)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == amf_event_report) {
        return;
    }
    if (amf_event_report->state) {
        OpenAPI_amf_event_state_free(amf_event_report->state);
        amf_event_report->state = NULL;
    }
    if (amf_event_report->time_stamp) {
        ogs_free(amf_event_report->time_stamp);
        amf_event_report->time_stamp = NULL;
    }
    if (amf_event_report->subscription_id) {
        ogs_free(amf_event_report->subscription_id);
        amf_event_report->subscription_id = NULL;
    }
    if (amf_event_report->supi) {
        ogs_free(amf_event_report->supi);
        amf_event_report->supi = NULL;
    }
    if (amf_event_report->area_list) {
        OpenAPI_list_for_each(amf_event_report->area_list, node) {
            OpenAPI_amf_event_area_free(node->data);
        }
        OpenAPI_list_free(amf_event_report->area_list);
        amf_event_report->area_list = NULL;
    }
    if (amf_event_report->gpsi) {
        ogs_free(amf_event_report->gpsi);
        amf_event_report->gpsi = NULL;
    }
    if (amf_event_report->pei) {
        ogs_free(amf_event_report->pei);
        amf_event_report->pei = NULL;
    }
    if (amf_event_report->location) {
        OpenAPI_user_location_free(amf_event_report->location);
        amf_event_report->location = NULL;
    }
    if (amf_event_report->additional_location) {
        OpenAPI_user_location_free(amf_event_report->additional_location);
        amf_event_report->additional_location = NULL;
    }
    if (amf_event_report->timezone) {
        ogs_free(amf_event_report->timezone);
        amf_event_report->timezone = NULL;
    }
    if (amf_event_report->access_type_list) {
        OpenAPI_list_free(amf_event_report->access_type_list);
        amf_event_report->access_type_list = NULL;
    }
    if (amf_event_report->rm_info_list) {
        OpenAPI_list_for_each(amf_event_report->rm_info_list, node) {
            OpenAPI_rm_info_free(node->data);
        }
        OpenAPI_list_free(amf_event_report->rm_info_list);
        amf_event_report->rm_info_list = NULL;
    }
    if (amf_event_report->cm_info_list) {
        OpenAPI_list_for_each(amf_event_report->cm_info_list, node) {
            OpenAPI_cm_info_free(node->data);
        }
        OpenAPI_list_free(amf_event_report->cm_info_list);
        amf_event_report->cm_info_list = NULL;
    }
    if (amf_event_report->comm_failure) {
        OpenAPI_communication_failure_free(amf_event_report->comm_failure);
        amf_event_report->comm_failure = NULL;
    }
    if (amf_event_report->_5gs_user_state_list) {
        OpenAPI_list_for_each(amf_event_report->_5gs_user_state_list, node) {
            OpenAPI_model_5_gs_user_state_info_free(node->data);
        }
        OpenAPI_list_free(amf_event_report->_5gs_user_state_list);
        amf_event_report->_5gs_user_state_list = NULL;
    }
    if (amf_event_report->type_code) {
        ogs_free(amf_event_report->type_code);
        amf_event_report->type_code = NULL;
    }
    if (amf_event_report->max_availability_time) {
        ogs_free(amf_event_report->max_availability_time);
        amf_event_report->max_availability_time = NULL;
    }
    if (amf_event_report->ue_id_ext) {
        OpenAPI_list_for_each(amf_event_report->ue_id_ext, node) {
            OpenAPI_ueid_ext_free(node->data);
        }
        OpenAPI_list_free(amf_event_report->ue_id_ext);
        amf_event_report->ue_id_ext = NULL;
    }
    if (amf_event_report->snssai_tai_list) {
        OpenAPI_list_for_each(amf_event_report->snssai_tai_list, node) {
            OpenAPI_snssai_tai_mapping_free(node->data);
        }
        OpenAPI_list_free(amf_event_report->snssai_tai_list);
        amf_event_report->snssai_tai_list = NULL;
    }
    if (amf_event_report->idle_status_indication) {
        OpenAPI_idle_status_indication_free(amf_event_report->idle_status_indication);
        amf_event_report->idle_status_indication = NULL;
    }
    if (amf_event_report->ue_access_behavior_trends) {
        OpenAPI_list_for_each(amf_event_report->ue_access_behavior_trends, node) {
            OpenAPI_ue_access_behavior_report_item_free(node->data);
        }
        OpenAPI_list_free(amf_event_report->ue_access_behavior_trends);
        amf_event_report->ue_access_behavior_trends = NULL;
    }
    if (amf_event_report->ue_location_trends) {
        OpenAPI_list_for_each(amf_event_report->ue_location_trends, node) {
            OpenAPI_ue_location_trends_report_item_free(node->data);
        }
        OpenAPI_list_free(amf_event_report->ue_location_trends);
        amf_event_report->ue_location_trends = NULL;
    }
    if (amf_event_report->mm_trans_location_report_list) {
        OpenAPI_list_for_each(amf_event_report->mm_trans_location_report_list, node) {
            OpenAPI_mm_transaction_location_report_item_free(node->data);
        }
        OpenAPI_list_free(amf_event_report->mm_trans_location_report_list);
        amf_event_report->mm_trans_location_report_list = NULL;
    }
    if (amf_event_report->mm_trans_slice_report_list) {
        OpenAPI_list_for_each(amf_event_report->mm_trans_slice_report_list, node) {
            OpenAPI_mm_transaction_slice_report_item_free(node->data);
        }
        OpenAPI_list_free(amf_event_report->mm_trans_slice_report_list);
        amf_event_report->mm_trans_slice_report_list = NULL;
    }
    if (amf_event_report->tai) {
        OpenAPI_tai_free(amf_event_report->tai);
        amf_event_report->tai = NULL;
    }
    if (amf_event_report->ue_pos_cap) {
        ogs_free(amf_event_report->ue_pos_cap);
        amf_event_report->ue_pos_cap = NULL;
    }
    if (amf_event_report->ue_up_pos_cap) {
        OpenAPI_list_free(amf_event_report->ue_up_pos_cap);
        amf_event_report->ue_up_pos_cap = NULL;
    }
    if (amf_event_report->signalling_measurement_info) {
        OpenAPI_signalling_measurement_info_free(amf_event_report->signalling_measurement_info);
        amf_event_report->signalling_measurement_info = NULL;
    }
    if (amf_event_report->signalling_measurement_ue_related_info) {
        OpenAPI_signalling_measurement_ue_related_info_free(amf_event_report->signalling_measurement_ue_related_info);
        amf_event_report->signalling_measurement_ue_related_info = NULL;
    }
    if (amf_event_report->expiry) {
        ogs_free(amf_event_report->expiry);
        amf_event_report->expiry = NULL;
    }
    ogs_free(amf_event_report);
}

cJSON *OpenAPI_amf_event_report_convertToJSON(OpenAPI_amf_event_report_t *amf_event_report)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (amf_event_report == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [AmfEventReport]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (amf_event_report->type == OpenAPI_amf_event_type_NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [type]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "type", OpenAPI_amf_event_type_ToString(amf_event_report->type)) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [type]");
        goto end;
    }

    if (!amf_event_report->state) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [state]");
        return NULL;
    }
    cJSON *state_local_JSON = OpenAPI_amf_event_state_convertToJSON(amf_event_report->state);
    if (state_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [state]");
        goto end;
    }
    cJSON_AddItemToObject(item, "state", state_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [state]");
        goto end;
    }

    if (!amf_event_report->time_stamp) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [time_stamp]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "timeStamp", amf_event_report->time_stamp) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [time_stamp]");
        goto end;
    }

    if (amf_event_report->subscription_id) {
    if (cJSON_AddStringToObject(item, "subscriptionId", amf_event_report->subscription_id) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [subscription_id]");
        goto end;
    }
    }

    if (amf_event_report->is_any_ue) {
    if (cJSON_AddBoolToObject(item, "anyUe", amf_event_report->any_ue) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [any_ue]");
        goto end;
    }
    }

    if (amf_event_report->supi) {
    if (cJSON_AddStringToObject(item, "supi", amf_event_report->supi) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [supi]");
        goto end;
    }
    }

    if (amf_event_report->area_list) {
    cJSON *area_listList = cJSON_AddArrayToObject(item, "areaList");
    if (area_listList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [area_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->area_list, node) {
        cJSON *itemLocal = OpenAPI_amf_event_area_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [area_list]");
            goto end;
        }
        cJSON_AddItemToArray(area_listList, itemLocal);
    }
    }

    if (amf_event_report->is_ref_id) {
    if (cJSON_AddNumberToObject(item, "refId", amf_event_report->ref_id) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [ref_id]");
        goto end;
    }
    }

    if (amf_event_report->gpsi) {
    if (cJSON_AddStringToObject(item, "gpsi", amf_event_report->gpsi) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [gpsi]");
        goto end;
    }
    }

    if (amf_event_report->pei) {
    if (cJSON_AddStringToObject(item, "pei", amf_event_report->pei) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [pei]");
        goto end;
    }
    }

    if (amf_event_report->location) {
    cJSON *location_local_JSON = OpenAPI_user_location_convertToJSON(amf_event_report->location);
    if (location_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [location]");
        goto end;
    }
    cJSON_AddItemToObject(item, "location", location_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [location]");
        goto end;
    }
    }

    if (amf_event_report->additional_location) {
    cJSON *additional_location_local_JSON = OpenAPI_user_location_convertToJSON(amf_event_report->additional_location);
    if (additional_location_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [additional_location]");
        goto end;
    }
    cJSON_AddItemToObject(item, "additionalLocation", additional_location_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [additional_location]");
        goto end;
    }
    }

    if (amf_event_report->timezone) {
    if (cJSON_AddStringToObject(item, "timezone", amf_event_report->timezone) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [timezone]");
        goto end;
    }
    }

    if (amf_event_report->access_type_list != OpenAPI_access_type_NULL) {
    cJSON *access_type_listList = cJSON_AddArrayToObject(item, "accessTypeList");
    if (access_type_listList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [access_type_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->access_type_list, node) {
        if (cJSON_AddStringToObject(access_type_listList, "", OpenAPI_access_type_ToString((intptr_t)node->data)) == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [access_type_list]");
            goto end;
        }
    }
    }

    if (amf_event_report->rm_info_list) {
    cJSON *rm_info_listList = cJSON_AddArrayToObject(item, "rmInfoList");
    if (rm_info_listList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [rm_info_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->rm_info_list, node) {
        cJSON *itemLocal = OpenAPI_rm_info_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [rm_info_list]");
            goto end;
        }
        cJSON_AddItemToArray(rm_info_listList, itemLocal);
    }
    }

    if (amf_event_report->cm_info_list) {
    cJSON *cm_info_listList = cJSON_AddArrayToObject(item, "cmInfoList");
    if (cm_info_listList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [cm_info_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->cm_info_list, node) {
        cJSON *itemLocal = OpenAPI_cm_info_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [cm_info_list]");
            goto end;
        }
        cJSON_AddItemToArray(cm_info_listList, itemLocal);
    }
    }

    if (amf_event_report->reachability != OpenAPI_ue_reachability_NULL) {
    if (cJSON_AddStringToObject(item, "reachability", OpenAPI_ue_reachability_ToString(amf_event_report->reachability)) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [reachability]");
        goto end;
    }
    }

    if (amf_event_report->comm_failure) {
    cJSON *comm_failure_local_JSON = OpenAPI_communication_failure_convertToJSON(amf_event_report->comm_failure);
    if (comm_failure_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [comm_failure]");
        goto end;
    }
    cJSON_AddItemToObject(item, "commFailure", comm_failure_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [comm_failure]");
        goto end;
    }
    }

    if (amf_event_report->loss_of_connect_reason != OpenAPI_loss_of_connectivity_reason_NULL) {
    if (cJSON_AddStringToObject(item, "lossOfConnectReason", OpenAPI_loss_of_connectivity_reason_ToString(amf_event_report->loss_of_connect_reason)) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [loss_of_connect_reason]");
        goto end;
    }
    }

    if (amf_event_report->is_number_of_ues) {
    if (cJSON_AddNumberToObject(item, "numberOfUes", amf_event_report->number_of_ues) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [number_of_ues]");
        goto end;
    }
    }

    if (amf_event_report->_5gs_user_state_list) {
    cJSON *_5gs_user_state_listList = cJSON_AddArrayToObject(item, "5gsUserStateList");
    if (_5gs_user_state_listList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [_5gs_user_state_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->_5gs_user_state_list, node) {
        cJSON *itemLocal = OpenAPI_model_5_gs_user_state_info_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [_5gs_user_state_list]");
            goto end;
        }
        cJSON_AddItemToArray(_5gs_user_state_listList, itemLocal);
    }
    }

    if (amf_event_report->type_code) {
    if (cJSON_AddStringToObject(item, "typeCode", amf_event_report->type_code) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [type_code]");
        goto end;
    }
    }

    if (amf_event_report->is_registration_number) {
    if (cJSON_AddNumberToObject(item, "registrationNumber", amf_event_report->registration_number) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [registration_number]");
        goto end;
    }
    }

    if (amf_event_report->max_availability_time) {
    if (cJSON_AddStringToObject(item, "maxAvailabilityTime", amf_event_report->max_availability_time) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [max_availability_time]");
        goto end;
    }
    }

    if (amf_event_report->ue_id_ext) {
    cJSON *ue_id_extList = cJSON_AddArrayToObject(item, "ueIdExt");
    if (ue_id_extList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [ue_id_ext]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->ue_id_ext, node) {
        cJSON *itemLocal = OpenAPI_ueid_ext_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [ue_id_ext]");
            goto end;
        }
        cJSON_AddItemToArray(ue_id_extList, itemLocal);
    }
    }

    if (amf_event_report->snssai_tai_list) {
    cJSON *snssai_tai_listList = cJSON_AddArrayToObject(item, "snssaiTaiList");
    if (snssai_tai_listList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [snssai_tai_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->snssai_tai_list, node) {
        cJSON *itemLocal = OpenAPI_snssai_tai_mapping_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [snssai_tai_list]");
            goto end;
        }
        cJSON_AddItemToArray(snssai_tai_listList, itemLocal);
    }
    }

    if (amf_event_report->idle_status_indication) {
    cJSON *idle_status_indication_local_JSON = OpenAPI_idle_status_indication_convertToJSON(amf_event_report->idle_status_indication);
    if (idle_status_indication_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [idle_status_indication]");
        goto end;
    }
    cJSON_AddItemToObject(item, "idleStatusIndication", idle_status_indication_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [idle_status_indication]");
        goto end;
    }
    }

    if (amf_event_report->ue_access_behavior_trends) {
    cJSON *ue_access_behavior_trendsList = cJSON_AddArrayToObject(item, "ueAccessBehaviorTrends");
    if (ue_access_behavior_trendsList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [ue_access_behavior_trends]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->ue_access_behavior_trends, node) {
        cJSON *itemLocal = OpenAPI_ue_access_behavior_report_item_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [ue_access_behavior_trends]");
            goto end;
        }
        cJSON_AddItemToArray(ue_access_behavior_trendsList, itemLocal);
    }
    }

    if (amf_event_report->ue_location_trends) {
    cJSON *ue_location_trendsList = cJSON_AddArrayToObject(item, "ueLocationTrends");
    if (ue_location_trendsList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [ue_location_trends]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->ue_location_trends, node) {
        cJSON *itemLocal = OpenAPI_ue_location_trends_report_item_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [ue_location_trends]");
            goto end;
        }
        cJSON_AddItemToArray(ue_location_trendsList, itemLocal);
    }
    }

    if (amf_event_report->mm_trans_location_report_list) {
    cJSON *mm_trans_location_report_listList = cJSON_AddArrayToObject(item, "mmTransLocationReportList");
    if (mm_trans_location_report_listList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [mm_trans_location_report_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->mm_trans_location_report_list, node) {
        cJSON *itemLocal = OpenAPI_mm_transaction_location_report_item_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [mm_trans_location_report_list]");
            goto end;
        }
        cJSON_AddItemToArray(mm_trans_location_report_listList, itemLocal);
    }
    }

    if (amf_event_report->mm_trans_slice_report_list) {
    cJSON *mm_trans_slice_report_listList = cJSON_AddArrayToObject(item, "mmTransSliceReportList");
    if (mm_trans_slice_report_listList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [mm_trans_slice_report_list]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->mm_trans_slice_report_list, node) {
        cJSON *itemLocal = OpenAPI_mm_transaction_slice_report_item_convertToJSON(node->data);
        if (itemLocal == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [mm_trans_slice_report_list]");
            goto end;
        }
        cJSON_AddItemToArray(mm_trans_slice_report_listList, itemLocal);
    }
    }

    if (amf_event_report->term_reason != OpenAPI_sub_termination_reason_NULL) {
    if (cJSON_AddStringToObject(item, "termReason", OpenAPI_sub_termination_reason_ToString(amf_event_report->term_reason)) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [term_reason]");
        goto end;
    }
    }

    if (amf_event_report->is_unavailability_period) {
    if (cJSON_AddNumberToObject(item, "unavailabilityPeriod", amf_event_report->unavailability_period) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [unavailability_period]");
        goto end;
    }
    }

    if (amf_event_report->traj_rep_reason != OpenAPI_trajectory_report_reason_NULL) {
    if (cJSON_AddStringToObject(item, "trajRepReason", OpenAPI_trajectory_report_reason_ToString(amf_event_report->traj_rep_reason)) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [traj_rep_reason]");
        goto end;
    }
    }

    if (amf_event_report->tai) {
    cJSON *tai_local_JSON = OpenAPI_tai_convertToJSON(amf_event_report->tai);
    if (tai_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [tai]");
        goto end;
    }
    cJSON_AddItemToObject(item, "tai", tai_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [tai]");
        goto end;
    }
    }

    if (amf_event_report->is_altitude) {
    if (cJSON_AddNumberToObject(item, "altitude", amf_event_report->altitude) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [altitude]");
        goto end;
    }
    }

    if (amf_event_report->ue_pos_cap) {
    if (cJSON_AddStringToObject(item, "uePosCap", amf_event_report->ue_pos_cap) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [ue_pos_cap]");
        goto end;
    }
    }

    if (amf_event_report->ue_up_pos_cap != OpenAPI_ue_up_positioning_capabilities_NULL) {
    cJSON *ue_up_pos_capList = cJSON_AddArrayToObject(item, "ueUpPosCap");
    if (ue_up_pos_capList == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [ue_up_pos_cap]");
        goto end;
    }
    OpenAPI_list_for_each(amf_event_report->ue_up_pos_cap, node) {
        if (cJSON_AddStringToObject(ue_up_pos_capList, "", OpenAPI_ue_up_positioning_capabilities_ToString((intptr_t)node->data)) == NULL) {
            ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [ue_up_pos_cap]");
            goto end;
        }
    }
    }

    if (amf_event_report->signalling_measurement_info) {
    cJSON *signalling_measurement_info_local_JSON = OpenAPI_signalling_measurement_info_convertToJSON(amf_event_report->signalling_measurement_info);
    if (signalling_measurement_info_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [signalling_measurement_info]");
        goto end;
    }
    cJSON_AddItemToObject(item, "signallingMeasurementInfo", signalling_measurement_info_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [signalling_measurement_info]");
        goto end;
    }
    }

    if (amf_event_report->uav_alt_rpt_failure_ind != OpenAPI_uav_alt_rpt_failure_cause_NULL) {
    if (cJSON_AddStringToObject(item, "uavAltRptFailureInd", OpenAPI_uav_alt_rpt_failure_cause_ToString(amf_event_report->uav_alt_rpt_failure_ind)) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [uav_alt_rpt_failure_ind]");
        goto end;
    }
    }

    if (amf_event_report->signalling_measurement_ue_related_info) {
    cJSON *signalling_measurement_ue_related_info_local_JSON = OpenAPI_signalling_measurement_ue_related_info_convertToJSON(amf_event_report->signalling_measurement_ue_related_info);
    if (signalling_measurement_ue_related_info_local_JSON == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [signalling_measurement_ue_related_info]");
        goto end;
    }
    cJSON_AddItemToObject(item, "signallingMeasurementUeRelatedInfo", signalling_measurement_ue_related_info_local_JSON);
    if (item->child == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [signalling_measurement_ue_related_info]");
        goto end;
    }
    }

    if (amf_event_report->expiry) {
    if (cJSON_AddStringToObject(item, "expiry", amf_event_report->expiry) == NULL) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed [expiry]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_amf_event_report_t *OpenAPI_amf_event_report_parseFromJSON(cJSON *amf_event_reportJSON)
{
    OpenAPI_amf_event_report_t *amf_event_report_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *type = NULL;
    OpenAPI_amf_event_type_e typeVariable = 0;
    cJSON *state = NULL;
    OpenAPI_amf_event_state_t *state_local_nonprim = NULL;
    cJSON *time_stamp = NULL;
    cJSON *subscription_id = NULL;
    cJSON *any_ue = NULL;
    cJSON *supi = NULL;
    cJSON *area_list = NULL;
    OpenAPI_list_t *area_listList = NULL;
    cJSON *ref_id = NULL;
    cJSON *gpsi = NULL;
    cJSON *pei = NULL;
    cJSON *location = NULL;
    OpenAPI_user_location_t *location_local_nonprim = NULL;
    cJSON *additional_location = NULL;
    OpenAPI_user_location_t *additional_location_local_nonprim = NULL;
    cJSON *timezone = NULL;
    cJSON *access_type_list = NULL;
    OpenAPI_list_t *access_type_listList = NULL;
    cJSON *rm_info_list = NULL;
    OpenAPI_list_t *rm_info_listList = NULL;
    cJSON *cm_info_list = NULL;
    OpenAPI_list_t *cm_info_listList = NULL;
    cJSON *reachability = NULL;
    OpenAPI_ue_reachability_e reachabilityVariable = 0;
    cJSON *comm_failure = NULL;
    OpenAPI_communication_failure_t *comm_failure_local_nonprim = NULL;
    cJSON *loss_of_connect_reason = NULL;
    OpenAPI_loss_of_connectivity_reason_e loss_of_connect_reasonVariable = 0;
    cJSON *number_of_ues = NULL;
    cJSON *_5gs_user_state_list = NULL;
    OpenAPI_list_t *_5gs_user_state_listList = NULL;
    cJSON *type_code = NULL;
    cJSON *registration_number = NULL;
    cJSON *max_availability_time = NULL;
    cJSON *ue_id_ext = NULL;
    OpenAPI_list_t *ue_id_extList = NULL;
    cJSON *snssai_tai_list = NULL;
    OpenAPI_list_t *snssai_tai_listList = NULL;
    cJSON *idle_status_indication = NULL;
    OpenAPI_idle_status_indication_t *idle_status_indication_local_nonprim = NULL;
    cJSON *ue_access_behavior_trends = NULL;
    OpenAPI_list_t *ue_access_behavior_trendsList = NULL;
    cJSON *ue_location_trends = NULL;
    OpenAPI_list_t *ue_location_trendsList = NULL;
    cJSON *mm_trans_location_report_list = NULL;
    OpenAPI_list_t *mm_trans_location_report_listList = NULL;
    cJSON *mm_trans_slice_report_list = NULL;
    OpenAPI_list_t *mm_trans_slice_report_listList = NULL;
    cJSON *term_reason = NULL;
    OpenAPI_sub_termination_reason_e term_reasonVariable = 0;
    cJSON *unavailability_period = NULL;
    cJSON *traj_rep_reason = NULL;
    OpenAPI_trajectory_report_reason_e traj_rep_reasonVariable = 0;
    cJSON *tai = NULL;
    OpenAPI_tai_t *tai_local_nonprim = NULL;
    cJSON *altitude = NULL;
    cJSON *ue_pos_cap = NULL;
    cJSON *ue_up_pos_cap = NULL;
    OpenAPI_list_t *ue_up_pos_capList = NULL;
    cJSON *signalling_measurement_info = NULL;
    OpenAPI_signalling_measurement_info_t *signalling_measurement_info_local_nonprim = NULL;
    cJSON *uav_alt_rpt_failure_ind = NULL;
    OpenAPI_uav_alt_rpt_failure_cause_e uav_alt_rpt_failure_indVariable = 0;
    cJSON *signalling_measurement_ue_related_info = NULL;
    OpenAPI_signalling_measurement_ue_related_info_t *signalling_measurement_ue_related_info_local_nonprim = NULL;
    cJSON *expiry = NULL;
    type = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "type");
    if (!type) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [type]");
        goto end;
    }
    if (!cJSON_IsString(type)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [type]");
        goto end;
    }
    typeVariable = OpenAPI_amf_event_type_FromString(type->valuestring);

    state = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "state");
    if (!state) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [state]");
        goto end;
    }
    state_local_nonprim = OpenAPI_amf_event_state_parseFromJSON(state);
    if (!state_local_nonprim) {
        ogs_error("OpenAPI_amf_event_state_parseFromJSON failed [state]");
        goto end;
    }

    time_stamp = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "timeStamp");
    if (!time_stamp) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [time_stamp]");
        goto end;
    }
    if (!cJSON_IsString(time_stamp) && !cJSON_IsNull(time_stamp)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [time_stamp]");
        goto end;
    }

    subscription_id = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "subscriptionId");
    if (subscription_id) {
    if (!cJSON_IsString(subscription_id) && !cJSON_IsNull(subscription_id)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [subscription_id]");
        goto end;
    }
    }

    any_ue = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "anyUe");
    if (any_ue) {
    if (!cJSON_IsBool(any_ue)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [any_ue]");
        goto end;
    }
    }

    supi = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "supi");
    if (supi) {
    if (!cJSON_IsString(supi) && !cJSON_IsNull(supi)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [supi]");
        goto end;
    }
    }

    area_list = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "areaList");
    if (area_list) {
        cJSON *area_list_local = NULL;
        if (!cJSON_IsArray(area_list)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [area_list]");
            goto end;
        }

        area_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(area_list_local, area_list) {
            if (!cJSON_IsObject(area_list_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [area_list]");
                goto end;
            }
            OpenAPI_amf_event_area_t *area_listItem = OpenAPI_amf_event_area_parseFromJSON(area_list_local);
            if (!area_listItem) {
                ogs_error("No area_listItem");
                goto end;
            }
            OpenAPI_list_add(area_listList, area_listItem);
        }
    }

    ref_id = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "refId");
    if (ref_id) {
    if (!cJSON_IsNumber(ref_id)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [ref_id]");
        goto end;
    }
    }

    gpsi = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "gpsi");
    if (gpsi) {
    if (!cJSON_IsString(gpsi) && !cJSON_IsNull(gpsi)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [gpsi]");
        goto end;
    }
    }

    pei = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "pei");
    if (pei) {
    if (!cJSON_IsString(pei) && !cJSON_IsNull(pei)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [pei]");
        goto end;
    }
    }

    location = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "location");
    if (location) {
    location_local_nonprim = OpenAPI_user_location_parseFromJSON(location);
    if (!location_local_nonprim) {
        ogs_error("OpenAPI_user_location_parseFromJSON failed [location]");
        goto end;
    }
    }

    additional_location = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "additionalLocation");
    if (additional_location) {
    additional_location_local_nonprim = OpenAPI_user_location_parseFromJSON(additional_location);
    if (!additional_location_local_nonprim) {
        ogs_error("OpenAPI_user_location_parseFromJSON failed [additional_location]");
        goto end;
    }
    }

    timezone = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "timezone");
    if (timezone) {
    if (!cJSON_IsString(timezone) && !cJSON_IsNull(timezone)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [timezone]");
        goto end;
    }
    }

    access_type_list = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "accessTypeList");
    if (access_type_list) {
        cJSON *access_type_list_local = NULL;
        if (!cJSON_IsArray(access_type_list)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [access_type_list]");
            goto end;
        }

        access_type_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(access_type_list_local, access_type_list) {
            OpenAPI_access_type_e localEnum = OpenAPI_access_type_NULL;
            if (!cJSON_IsString(access_type_list_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [access_type_list]");
                goto end;
            }
            localEnum = OpenAPI_access_type_FromString(access_type_list_local->valuestring);
            if (!localEnum) {
                ogs_info("Enum value \"%s\" for field \"access_type_list\" is not supported. Ignoring it ...",
                         access_type_list_local->valuestring);
            } else {
                OpenAPI_list_add(access_type_listList, (void *)localEnum);
            }
        }
        if (access_type_listList->count == 0) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed: Expected access_type_listList to not be empty (after ignoring unsupported enum values).");
            goto end;
        }
    }

    rm_info_list = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "rmInfoList");
    if (rm_info_list) {
        cJSON *rm_info_list_local = NULL;
        if (!cJSON_IsArray(rm_info_list)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [rm_info_list]");
            goto end;
        }

        rm_info_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(rm_info_list_local, rm_info_list) {
            if (!cJSON_IsObject(rm_info_list_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [rm_info_list]");
                goto end;
            }
            OpenAPI_rm_info_t *rm_info_listItem = OpenAPI_rm_info_parseFromJSON(rm_info_list_local);
            if (!rm_info_listItem) {
                ogs_error("No rm_info_listItem");
                goto end;
            }
            OpenAPI_list_add(rm_info_listList, rm_info_listItem);
        }
    }

    cm_info_list = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "cmInfoList");
    if (cm_info_list) {
        cJSON *cm_info_list_local = NULL;
        if (!cJSON_IsArray(cm_info_list)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [cm_info_list]");
            goto end;
        }

        cm_info_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(cm_info_list_local, cm_info_list) {
            if (!cJSON_IsObject(cm_info_list_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [cm_info_list]");
                goto end;
            }
            OpenAPI_cm_info_t *cm_info_listItem = OpenAPI_cm_info_parseFromJSON(cm_info_list_local);
            if (!cm_info_listItem) {
                ogs_error("No cm_info_listItem");
                goto end;
            }
            OpenAPI_list_add(cm_info_listList, cm_info_listItem);
        }
    }

    reachability = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "reachability");
    if (reachability) {
    if (!cJSON_IsString(reachability)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [reachability]");
        goto end;
    }
    reachabilityVariable = OpenAPI_ue_reachability_FromString(reachability->valuestring);
    }

    comm_failure = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "commFailure");
    if (comm_failure) {
    comm_failure_local_nonprim = OpenAPI_communication_failure_parseFromJSON(comm_failure);
    if (!comm_failure_local_nonprim) {
        ogs_error("OpenAPI_communication_failure_parseFromJSON failed [comm_failure]");
        goto end;
    }
    }

    loss_of_connect_reason = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "lossOfConnectReason");
    if (loss_of_connect_reason) {
    if (!cJSON_IsString(loss_of_connect_reason)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [loss_of_connect_reason]");
        goto end;
    }
    loss_of_connect_reasonVariable = OpenAPI_loss_of_connectivity_reason_FromString(loss_of_connect_reason->valuestring);
    }

    number_of_ues = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "numberOfUes");
    if (number_of_ues) {
    if (!cJSON_IsNumber(number_of_ues)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [number_of_ues]");
        goto end;
    }
    }

    _5gs_user_state_list = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "5gsUserStateList");
    if (_5gs_user_state_list) {
        cJSON *_5gs_user_state_list_local = NULL;
        if (!cJSON_IsArray(_5gs_user_state_list)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [_5gs_user_state_list]");
            goto end;
        }

        _5gs_user_state_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(_5gs_user_state_list_local, _5gs_user_state_list) {
            if (!cJSON_IsObject(_5gs_user_state_list_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [_5gs_user_state_list]");
                goto end;
            }
            OpenAPI_model_5_gs_user_state_info_t *_5gs_user_state_listItem = OpenAPI_model_5_gs_user_state_info_parseFromJSON(_5gs_user_state_list_local);
            if (!_5gs_user_state_listItem) {
                ogs_error("No _5gs_user_state_listItem");
                goto end;
            }
            OpenAPI_list_add(_5gs_user_state_listList, _5gs_user_state_listItem);
        }
    }

    type_code = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "typeCode");
    if (type_code) {
    if (!cJSON_IsString(type_code) && !cJSON_IsNull(type_code)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [type_code]");
        goto end;
    }
    }

    registration_number = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "registrationNumber");
    if (registration_number) {
    if (!cJSON_IsNumber(registration_number)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [registration_number]");
        goto end;
    }
    }

    max_availability_time = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "maxAvailabilityTime");
    if (max_availability_time) {
    if (!cJSON_IsString(max_availability_time) && !cJSON_IsNull(max_availability_time)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [max_availability_time]");
        goto end;
    }
    }

    ue_id_ext = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "ueIdExt");
    if (ue_id_ext) {
        cJSON *ue_id_ext_local = NULL;
        if (!cJSON_IsArray(ue_id_ext)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [ue_id_ext]");
            goto end;
        }

        ue_id_extList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_id_ext_local, ue_id_ext) {
            if (!cJSON_IsObject(ue_id_ext_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [ue_id_ext]");
                goto end;
            }
            OpenAPI_ueid_ext_t *ue_id_extItem = OpenAPI_ueid_ext_parseFromJSON(ue_id_ext_local);
            if (!ue_id_extItem) {
                ogs_error("No ue_id_extItem");
                goto end;
            }
            OpenAPI_list_add(ue_id_extList, ue_id_extItem);
        }
    }

    snssai_tai_list = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "snssaiTaiList");
    if (snssai_tai_list) {
        cJSON *snssai_tai_list_local = NULL;
        if (!cJSON_IsArray(snssai_tai_list)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [snssai_tai_list]");
            goto end;
        }

        snssai_tai_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(snssai_tai_list_local, snssai_tai_list) {
            if (!cJSON_IsObject(snssai_tai_list_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [snssai_tai_list]");
                goto end;
            }
            OpenAPI_snssai_tai_mapping_t *snssai_tai_listItem = OpenAPI_snssai_tai_mapping_parseFromJSON(snssai_tai_list_local);
            if (!snssai_tai_listItem) {
                ogs_error("No snssai_tai_listItem");
                goto end;
            }
            OpenAPI_list_add(snssai_tai_listList, snssai_tai_listItem);
        }
    }

    idle_status_indication = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "idleStatusIndication");
    if (idle_status_indication) {
    idle_status_indication_local_nonprim = OpenAPI_idle_status_indication_parseFromJSON(idle_status_indication);
    if (!idle_status_indication_local_nonprim) {
        ogs_error("OpenAPI_idle_status_indication_parseFromJSON failed [idle_status_indication]");
        goto end;
    }
    }

    ue_access_behavior_trends = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "ueAccessBehaviorTrends");
    if (ue_access_behavior_trends) {
        cJSON *ue_access_behavior_trends_local = NULL;
        if (!cJSON_IsArray(ue_access_behavior_trends)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [ue_access_behavior_trends]");
            goto end;
        }

        ue_access_behavior_trendsList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_access_behavior_trends_local, ue_access_behavior_trends) {
            if (!cJSON_IsObject(ue_access_behavior_trends_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [ue_access_behavior_trends]");
                goto end;
            }
            OpenAPI_ue_access_behavior_report_item_t *ue_access_behavior_trendsItem = OpenAPI_ue_access_behavior_report_item_parseFromJSON(ue_access_behavior_trends_local);
            if (!ue_access_behavior_trendsItem) {
                ogs_error("No ue_access_behavior_trendsItem");
                goto end;
            }
            OpenAPI_list_add(ue_access_behavior_trendsList, ue_access_behavior_trendsItem);
        }
    }

    ue_location_trends = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "ueLocationTrends");
    if (ue_location_trends) {
        cJSON *ue_location_trends_local = NULL;
        if (!cJSON_IsArray(ue_location_trends)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [ue_location_trends]");
            goto end;
        }

        ue_location_trendsList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_location_trends_local, ue_location_trends) {
            if (!cJSON_IsObject(ue_location_trends_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [ue_location_trends]");
                goto end;
            }
            OpenAPI_ue_location_trends_report_item_t *ue_location_trendsItem = OpenAPI_ue_location_trends_report_item_parseFromJSON(ue_location_trends_local);
            if (!ue_location_trendsItem) {
                ogs_error("No ue_location_trendsItem");
                goto end;
            }
            OpenAPI_list_add(ue_location_trendsList, ue_location_trendsItem);
        }
    }

    mm_trans_location_report_list = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "mmTransLocationReportList");
    if (mm_trans_location_report_list) {
        cJSON *mm_trans_location_report_list_local = NULL;
        if (!cJSON_IsArray(mm_trans_location_report_list)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [mm_trans_location_report_list]");
            goto end;
        }

        mm_trans_location_report_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(mm_trans_location_report_list_local, mm_trans_location_report_list) {
            if (!cJSON_IsObject(mm_trans_location_report_list_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [mm_trans_location_report_list]");
                goto end;
            }
            OpenAPI_mm_transaction_location_report_item_t *mm_trans_location_report_listItem = OpenAPI_mm_transaction_location_report_item_parseFromJSON(mm_trans_location_report_list_local);
            if (!mm_trans_location_report_listItem) {
                ogs_error("No mm_trans_location_report_listItem");
                goto end;
            }
            OpenAPI_list_add(mm_trans_location_report_listList, mm_trans_location_report_listItem);
        }
    }

    mm_trans_slice_report_list = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "mmTransSliceReportList");
    if (mm_trans_slice_report_list) {
        cJSON *mm_trans_slice_report_list_local = NULL;
        if (!cJSON_IsArray(mm_trans_slice_report_list)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [mm_trans_slice_report_list]");
            goto end;
        }

        mm_trans_slice_report_listList = OpenAPI_list_create();

        cJSON_ArrayForEach(mm_trans_slice_report_list_local, mm_trans_slice_report_list) {
            if (!cJSON_IsObject(mm_trans_slice_report_list_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [mm_trans_slice_report_list]");
                goto end;
            }
            OpenAPI_mm_transaction_slice_report_item_t *mm_trans_slice_report_listItem = OpenAPI_mm_transaction_slice_report_item_parseFromJSON(mm_trans_slice_report_list_local);
            if (!mm_trans_slice_report_listItem) {
                ogs_error("No mm_trans_slice_report_listItem");
                goto end;
            }
            OpenAPI_list_add(mm_trans_slice_report_listList, mm_trans_slice_report_listItem);
        }
    }

    term_reason = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "termReason");
    if (term_reason) {
    if (!cJSON_IsString(term_reason)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [term_reason]");
        goto end;
    }
    term_reasonVariable = OpenAPI_sub_termination_reason_FromString(term_reason->valuestring);
    }

    unavailability_period = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "unavailabilityPeriod");
    if (unavailability_period) {
    if (!cJSON_IsNumber(unavailability_period)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [unavailability_period]");
        goto end;
    }
    }

    traj_rep_reason = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "trajRepReason");
    if (traj_rep_reason) {
    if (!cJSON_IsString(traj_rep_reason)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [traj_rep_reason]");
        goto end;
    }
    traj_rep_reasonVariable = OpenAPI_trajectory_report_reason_FromString(traj_rep_reason->valuestring);
    }

    tai = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "tai");
    if (tai) {
    tai_local_nonprim = OpenAPI_tai_parseFromJSON(tai);
    if (!tai_local_nonprim) {
        ogs_error("OpenAPI_tai_parseFromJSON failed [tai]");
        goto end;
    }
    }

    altitude = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "altitude");
    if (altitude) {
    if (!cJSON_IsNumber(altitude)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [altitude]");
        goto end;
    }
    }

    ue_pos_cap = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "uePosCap");
    if (ue_pos_cap) {
    if (!cJSON_IsString(ue_pos_cap) && !cJSON_IsNull(ue_pos_cap)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [ue_pos_cap]");
        goto end;
    }
    }

    ue_up_pos_cap = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "ueUpPosCap");
    if (ue_up_pos_cap) {
        cJSON *ue_up_pos_cap_local = NULL;
        if (!cJSON_IsArray(ue_up_pos_cap)) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [ue_up_pos_cap]");
            goto end;
        }

        ue_up_pos_capList = OpenAPI_list_create();

        cJSON_ArrayForEach(ue_up_pos_cap_local, ue_up_pos_cap) {
            OpenAPI_ue_up_positioning_capabilities_e localEnum = OpenAPI_ue_up_positioning_capabilities_NULL;
            if (!cJSON_IsString(ue_up_pos_cap_local)) {
                ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [ue_up_pos_cap]");
                goto end;
            }
            localEnum = OpenAPI_ue_up_positioning_capabilities_FromString(ue_up_pos_cap_local->valuestring);
            if (!localEnum) {
                ogs_info("Enum value \"%s\" for field \"ue_up_pos_cap\" is not supported. Ignoring it ...",
                         ue_up_pos_cap_local->valuestring);
            } else {
                OpenAPI_list_add(ue_up_pos_capList, (void *)localEnum);
            }
        }
        if (ue_up_pos_capList->count == 0) {
            ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed: Expected ue_up_pos_capList to not be empty (after ignoring unsupported enum values).");
            goto end;
        }
    }

    signalling_measurement_info = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "signallingMeasurementInfo");
    if (signalling_measurement_info) {
    signalling_measurement_info_local_nonprim = OpenAPI_signalling_measurement_info_parseFromJSON(signalling_measurement_info);
    if (!signalling_measurement_info_local_nonprim) {
        ogs_error("OpenAPI_signalling_measurement_info_parseFromJSON failed [signalling_measurement_info]");
        goto end;
    }
    }

    uav_alt_rpt_failure_ind = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "uavAltRptFailureInd");
    if (uav_alt_rpt_failure_ind) {
    if (!cJSON_IsString(uav_alt_rpt_failure_ind)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [uav_alt_rpt_failure_ind]");
        goto end;
    }
    uav_alt_rpt_failure_indVariable = OpenAPI_uav_alt_rpt_failure_cause_FromString(uav_alt_rpt_failure_ind->valuestring);
    }

    signalling_measurement_ue_related_info = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "signallingMeasurementUeRelatedInfo");
    if (signalling_measurement_ue_related_info) {
    signalling_measurement_ue_related_info_local_nonprim = OpenAPI_signalling_measurement_ue_related_info_parseFromJSON(signalling_measurement_ue_related_info);
    if (!signalling_measurement_ue_related_info_local_nonprim) {
        ogs_error("OpenAPI_signalling_measurement_ue_related_info_parseFromJSON failed [signalling_measurement_ue_related_info]");
        goto end;
    }
    }

    expiry = cJSON_GetObjectItemCaseSensitive(amf_event_reportJSON, "expiry");
    if (expiry) {
    if (!cJSON_IsString(expiry) && !cJSON_IsNull(expiry)) {
        ogs_error("OpenAPI_amf_event_report_parseFromJSON() failed [expiry]");
        goto end;
    }
    }

    amf_event_report_local_var = OpenAPI_amf_event_report_create (
        typeVariable,
        state_local_nonprim,
        ogs_strdup(time_stamp->valuestring),
        subscription_id && !cJSON_IsNull(subscription_id) ? ogs_strdup(subscription_id->valuestring) : NULL,
        any_ue ? true : false,
        any_ue ? any_ue->valueint : 0,
        supi && !cJSON_IsNull(supi) ? ogs_strdup(supi->valuestring) : NULL,
        area_list ? area_listList : NULL,
        ref_id ? true : false,
        ref_id ? ref_id->valuedouble : 0,
        gpsi && !cJSON_IsNull(gpsi) ? ogs_strdup(gpsi->valuestring) : NULL,
        pei && !cJSON_IsNull(pei) ? ogs_strdup(pei->valuestring) : NULL,
        location ? location_local_nonprim : NULL,
        additional_location ? additional_location_local_nonprim : NULL,
        timezone && !cJSON_IsNull(timezone) ? ogs_strdup(timezone->valuestring) : NULL,
        access_type_list ? access_type_listList : NULL,
        rm_info_list ? rm_info_listList : NULL,
        cm_info_list ? cm_info_listList : NULL,
        reachability ? reachabilityVariable : 0,
        comm_failure ? comm_failure_local_nonprim : NULL,
        loss_of_connect_reason ? loss_of_connect_reasonVariable : 0,
        number_of_ues ? true : false,
        number_of_ues ? number_of_ues->valuedouble : 0,
        _5gs_user_state_list ? _5gs_user_state_listList : NULL,
        type_code && !cJSON_IsNull(type_code) ? ogs_strdup(type_code->valuestring) : NULL,
        registration_number ? true : false,
        registration_number ? registration_number->valuedouble : 0,
        max_availability_time && !cJSON_IsNull(max_availability_time) ? ogs_strdup(max_availability_time->valuestring) : NULL,
        ue_id_ext ? ue_id_extList : NULL,
        snssai_tai_list ? snssai_tai_listList : NULL,
        idle_status_indication ? idle_status_indication_local_nonprim : NULL,
        ue_access_behavior_trends ? ue_access_behavior_trendsList : NULL,
        ue_location_trends ? ue_location_trendsList : NULL,
        mm_trans_location_report_list ? mm_trans_location_report_listList : NULL,
        mm_trans_slice_report_list ? mm_trans_slice_report_listList : NULL,
        term_reason ? term_reasonVariable : 0,
        unavailability_period ? true : false,
        unavailability_period ? unavailability_period->valuedouble : 0,
        traj_rep_reason ? traj_rep_reasonVariable : 0,
        tai ? tai_local_nonprim : NULL,
        altitude ? true : false,
        altitude ? altitude->valuedouble : 0,
        ue_pos_cap && !cJSON_IsNull(ue_pos_cap) ? ogs_strdup(ue_pos_cap->valuestring) : NULL,
        ue_up_pos_cap ? ue_up_pos_capList : NULL,
        signalling_measurement_info ? signalling_measurement_info_local_nonprim : NULL,
        uav_alt_rpt_failure_ind ? uav_alt_rpt_failure_indVariable : 0,
        signalling_measurement_ue_related_info ? signalling_measurement_ue_related_info_local_nonprim : NULL,
        expiry && !cJSON_IsNull(expiry) ? ogs_strdup(expiry->valuestring) : NULL
    );

    return amf_event_report_local_var;
end:
    if (state_local_nonprim) {
        OpenAPI_amf_event_state_free(state_local_nonprim);
        state_local_nonprim = NULL;
    }
    if (area_listList) {
        OpenAPI_list_for_each(area_listList, node) {
            OpenAPI_amf_event_area_free(node->data);
        }
        OpenAPI_list_free(area_listList);
        area_listList = NULL;
    }
    if (location_local_nonprim) {
        OpenAPI_user_location_free(location_local_nonprim);
        location_local_nonprim = NULL;
    }
    if (additional_location_local_nonprim) {
        OpenAPI_user_location_free(additional_location_local_nonprim);
        additional_location_local_nonprim = NULL;
    }
    if (access_type_listList) {
        OpenAPI_list_free(access_type_listList);
        access_type_listList = NULL;
    }
    if (rm_info_listList) {
        OpenAPI_list_for_each(rm_info_listList, node) {
            OpenAPI_rm_info_free(node->data);
        }
        OpenAPI_list_free(rm_info_listList);
        rm_info_listList = NULL;
    }
    if (cm_info_listList) {
        OpenAPI_list_for_each(cm_info_listList, node) {
            OpenAPI_cm_info_free(node->data);
        }
        OpenAPI_list_free(cm_info_listList);
        cm_info_listList = NULL;
    }
    if (comm_failure_local_nonprim) {
        OpenAPI_communication_failure_free(comm_failure_local_nonprim);
        comm_failure_local_nonprim = NULL;
    }
    if (_5gs_user_state_listList) {
        OpenAPI_list_for_each(_5gs_user_state_listList, node) {
            OpenAPI_model_5_gs_user_state_info_free(node->data);
        }
        OpenAPI_list_free(_5gs_user_state_listList);
        _5gs_user_state_listList = NULL;
    }
    if (ue_id_extList) {
        OpenAPI_list_for_each(ue_id_extList, node) {
            OpenAPI_ueid_ext_free(node->data);
        }
        OpenAPI_list_free(ue_id_extList);
        ue_id_extList = NULL;
    }
    if (snssai_tai_listList) {
        OpenAPI_list_for_each(snssai_tai_listList, node) {
            OpenAPI_snssai_tai_mapping_free(node->data);
        }
        OpenAPI_list_free(snssai_tai_listList);
        snssai_tai_listList = NULL;
    }
    if (idle_status_indication_local_nonprim) {
        OpenAPI_idle_status_indication_free(idle_status_indication_local_nonprim);
        idle_status_indication_local_nonprim = NULL;
    }
    if (ue_access_behavior_trendsList) {
        OpenAPI_list_for_each(ue_access_behavior_trendsList, node) {
            OpenAPI_ue_access_behavior_report_item_free(node->data);
        }
        OpenAPI_list_free(ue_access_behavior_trendsList);
        ue_access_behavior_trendsList = NULL;
    }
    if (ue_location_trendsList) {
        OpenAPI_list_for_each(ue_location_trendsList, node) {
            OpenAPI_ue_location_trends_report_item_free(node->data);
        }
        OpenAPI_list_free(ue_location_trendsList);
        ue_location_trendsList = NULL;
    }
    if (mm_trans_location_report_listList) {
        OpenAPI_list_for_each(mm_trans_location_report_listList, node) {
            OpenAPI_mm_transaction_location_report_item_free(node->data);
        }
        OpenAPI_list_free(mm_trans_location_report_listList);
        mm_trans_location_report_listList = NULL;
    }
    if (mm_trans_slice_report_listList) {
        OpenAPI_list_for_each(mm_trans_slice_report_listList, node) {
            OpenAPI_mm_transaction_slice_report_item_free(node->data);
        }
        OpenAPI_list_free(mm_trans_slice_report_listList);
        mm_trans_slice_report_listList = NULL;
    }
    if (tai_local_nonprim) {
        OpenAPI_tai_free(tai_local_nonprim);
        tai_local_nonprim = NULL;
    }
    if (ue_up_pos_capList) {
        OpenAPI_list_free(ue_up_pos_capList);
        ue_up_pos_capList = NULL;
    }
    if (signalling_measurement_info_local_nonprim) {
        OpenAPI_signalling_measurement_info_free(signalling_measurement_info_local_nonprim);
        signalling_measurement_info_local_nonprim = NULL;
    }
    if (signalling_measurement_ue_related_info_local_nonprim) {
        OpenAPI_signalling_measurement_ue_related_info_free(signalling_measurement_ue_related_info_local_nonprim);
        signalling_measurement_ue_related_info_local_nonprim = NULL;
    }
    return NULL;
}

OpenAPI_amf_event_report_t *OpenAPI_amf_event_report_copy(OpenAPI_amf_event_report_t *dst, OpenAPI_amf_event_report_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_amf_event_report_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_amf_event_report_convertToJSON() failed");
        return NULL;
    }

    content = cJSON_Print(item);
    cJSON_Delete(item);

    if (!content) {
        ogs_error("cJSON_Print() failed");
        return NULL;
    }

    item = cJSON_Parse(content);
    ogs_free(content);
    if (!item) {
        ogs_error("cJSON_Parse() failed");
        return NULL;
    }

    OpenAPI_amf_event_report_free(dst);
    dst = OpenAPI_amf_event_report_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

