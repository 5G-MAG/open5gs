
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "ue_signalling_info.h"

OpenAPI_ue_signalling_info_t *OpenAPI_ue_signalling_info_create(
    OpenAPI_ue_signalling_type_e ue_signalling_type,
    bool is_num_of_req,
    int num_of_req,
    bool is_avg_resp_time,
    int avg_resp_time,
    bool is_num_of_req_unresp,
    int num_of_req_unresp,
    bool is_num_of_req_reject,
    int num_of_req_reject,
    bool is_num_of_posterior_req,
    int num_of_posterior_req,
    OpenAPI_ue_signalling_failure_reason_e reason_of_failure
)
{
    OpenAPI_ue_signalling_info_t *ue_signalling_info_local_var = ogs_malloc(sizeof(OpenAPI_ue_signalling_info_t));
    ogs_assert(ue_signalling_info_local_var);

    ue_signalling_info_local_var->ue_signalling_type = ue_signalling_type;
    ue_signalling_info_local_var->is_num_of_req = is_num_of_req;
    ue_signalling_info_local_var->num_of_req = num_of_req;
    ue_signalling_info_local_var->is_avg_resp_time = is_avg_resp_time;
    ue_signalling_info_local_var->avg_resp_time = avg_resp_time;
    ue_signalling_info_local_var->is_num_of_req_unresp = is_num_of_req_unresp;
    ue_signalling_info_local_var->num_of_req_unresp = num_of_req_unresp;
    ue_signalling_info_local_var->is_num_of_req_reject = is_num_of_req_reject;
    ue_signalling_info_local_var->num_of_req_reject = num_of_req_reject;
    ue_signalling_info_local_var->is_num_of_posterior_req = is_num_of_posterior_req;
    ue_signalling_info_local_var->num_of_posterior_req = num_of_posterior_req;
    ue_signalling_info_local_var->reason_of_failure = reason_of_failure;

    return ue_signalling_info_local_var;
}

void OpenAPI_ue_signalling_info_free(OpenAPI_ue_signalling_info_t *ue_signalling_info)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == ue_signalling_info) {
        return;
    }
    ogs_free(ue_signalling_info);
}

cJSON *OpenAPI_ue_signalling_info_convertToJSON(OpenAPI_ue_signalling_info_t *ue_signalling_info)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (ue_signalling_info == NULL) {
        ogs_error("OpenAPI_ue_signalling_info_convertToJSON() failed [UeSignallingInfo]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (ue_signalling_info->ue_signalling_type != OpenAPI_ue_signalling_type_NULL) {
    if (cJSON_AddStringToObject(item, "ueSignallingType", OpenAPI_ue_signalling_type_ToString(ue_signalling_info->ue_signalling_type)) == NULL) {
        ogs_error("OpenAPI_ue_signalling_info_convertToJSON() failed [ue_signalling_type]");
        goto end;
    }
    }

    if (ue_signalling_info->is_num_of_req) {
    if (cJSON_AddNumberToObject(item, "numOfReq", ue_signalling_info->num_of_req) == NULL) {
        ogs_error("OpenAPI_ue_signalling_info_convertToJSON() failed [num_of_req]");
        goto end;
    }
    }

    if (ue_signalling_info->is_avg_resp_time) {
    if (cJSON_AddNumberToObject(item, "avgRespTime", ue_signalling_info->avg_resp_time) == NULL) {
        ogs_error("OpenAPI_ue_signalling_info_convertToJSON() failed [avg_resp_time]");
        goto end;
    }
    }

    if (ue_signalling_info->is_num_of_req_unresp) {
    if (cJSON_AddNumberToObject(item, "numOfReqUnresp", ue_signalling_info->num_of_req_unresp) == NULL) {
        ogs_error("OpenAPI_ue_signalling_info_convertToJSON() failed [num_of_req_unresp]");
        goto end;
    }
    }

    if (ue_signalling_info->is_num_of_req_reject) {
    if (cJSON_AddNumberToObject(item, "numOfReqReject", ue_signalling_info->num_of_req_reject) == NULL) {
        ogs_error("OpenAPI_ue_signalling_info_convertToJSON() failed [num_of_req_reject]");
        goto end;
    }
    }

    if (ue_signalling_info->is_num_of_posterior_req) {
    if (cJSON_AddNumberToObject(item, "numOfPosteriorReq", ue_signalling_info->num_of_posterior_req) == NULL) {
        ogs_error("OpenAPI_ue_signalling_info_convertToJSON() failed [num_of_posterior_req]");
        goto end;
    }
    }

    if (ue_signalling_info->reason_of_failure != OpenAPI_ue_signalling_failure_reason_NULL) {
    if (cJSON_AddStringToObject(item, "reasonOfFailure", OpenAPI_ue_signalling_failure_reason_ToString(ue_signalling_info->reason_of_failure)) == NULL) {
        ogs_error("OpenAPI_ue_signalling_info_convertToJSON() failed [reason_of_failure]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_ue_signalling_info_t *OpenAPI_ue_signalling_info_parseFromJSON(cJSON *ue_signalling_infoJSON)
{
    OpenAPI_ue_signalling_info_t *ue_signalling_info_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *ue_signalling_type = NULL;
    OpenAPI_ue_signalling_type_e ue_signalling_typeVariable = 0;
    cJSON *num_of_req = NULL;
    cJSON *avg_resp_time = NULL;
    cJSON *num_of_req_unresp = NULL;
    cJSON *num_of_req_reject = NULL;
    cJSON *num_of_posterior_req = NULL;
    cJSON *reason_of_failure = NULL;
    OpenAPI_ue_signalling_failure_reason_e reason_of_failureVariable = 0;
    ue_signalling_type = cJSON_GetObjectItemCaseSensitive(ue_signalling_infoJSON, "ueSignallingType");
    if (ue_signalling_type) {
    if (!cJSON_IsString(ue_signalling_type)) {
        ogs_error("OpenAPI_ue_signalling_info_parseFromJSON() failed [ue_signalling_type]");
        goto end;
    }
    ue_signalling_typeVariable = OpenAPI_ue_signalling_type_FromString(ue_signalling_type->valuestring);
    }

    num_of_req = cJSON_GetObjectItemCaseSensitive(ue_signalling_infoJSON, "numOfReq");
    if (num_of_req) {
    if (!cJSON_IsNumber(num_of_req)) {
        ogs_error("OpenAPI_ue_signalling_info_parseFromJSON() failed [num_of_req]");
        goto end;
    }
    }

    avg_resp_time = cJSON_GetObjectItemCaseSensitive(ue_signalling_infoJSON, "avgRespTime");
    if (avg_resp_time) {
    if (!cJSON_IsNumber(avg_resp_time)) {
        ogs_error("OpenAPI_ue_signalling_info_parseFromJSON() failed [avg_resp_time]");
        goto end;
    }
    }

    num_of_req_unresp = cJSON_GetObjectItemCaseSensitive(ue_signalling_infoJSON, "numOfReqUnresp");
    if (num_of_req_unresp) {
    if (!cJSON_IsNumber(num_of_req_unresp)) {
        ogs_error("OpenAPI_ue_signalling_info_parseFromJSON() failed [num_of_req_unresp]");
        goto end;
    }
    }

    num_of_req_reject = cJSON_GetObjectItemCaseSensitive(ue_signalling_infoJSON, "numOfReqReject");
    if (num_of_req_reject) {
    if (!cJSON_IsNumber(num_of_req_reject)) {
        ogs_error("OpenAPI_ue_signalling_info_parseFromJSON() failed [num_of_req_reject]");
        goto end;
    }
    }

    num_of_posterior_req = cJSON_GetObjectItemCaseSensitive(ue_signalling_infoJSON, "numOfPosteriorReq");
    if (num_of_posterior_req) {
    if (!cJSON_IsNumber(num_of_posterior_req)) {
        ogs_error("OpenAPI_ue_signalling_info_parseFromJSON() failed [num_of_posterior_req]");
        goto end;
    }
    }

    reason_of_failure = cJSON_GetObjectItemCaseSensitive(ue_signalling_infoJSON, "reasonOfFailure");
    if (reason_of_failure) {
    if (!cJSON_IsString(reason_of_failure)) {
        ogs_error("OpenAPI_ue_signalling_info_parseFromJSON() failed [reason_of_failure]");
        goto end;
    }
    reason_of_failureVariable = OpenAPI_ue_signalling_failure_reason_FromString(reason_of_failure->valuestring);
    }

    ue_signalling_info_local_var = OpenAPI_ue_signalling_info_create (
        ue_signalling_type ? ue_signalling_typeVariable : 0,
        num_of_req ? true : false,
        num_of_req ? num_of_req->valuedouble : 0,
        avg_resp_time ? true : false,
        avg_resp_time ? avg_resp_time->valuedouble : 0,
        num_of_req_unresp ? true : false,
        num_of_req_unresp ? num_of_req_unresp->valuedouble : 0,
        num_of_req_reject ? true : false,
        num_of_req_reject ? num_of_req_reject->valuedouble : 0,
        num_of_posterior_req ? true : false,
        num_of_posterior_req ? num_of_posterior_req->valuedouble : 0,
        reason_of_failure ? reason_of_failureVariable : 0
    );

    return ue_signalling_info_local_var;
end:
    return NULL;
}

OpenAPI_ue_signalling_info_t *OpenAPI_ue_signalling_info_copy(OpenAPI_ue_signalling_info_t *dst, OpenAPI_ue_signalling_info_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_ue_signalling_info_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_ue_signalling_info_convertToJSON() failed");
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

    OpenAPI_ue_signalling_info_free(dst);
    dst = OpenAPI_ue_signalling_info_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

