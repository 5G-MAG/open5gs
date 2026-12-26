
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "nf_signalling_info_per_service.h"

OpenAPI_nf_signalling_info_per_service_t *OpenAPI_nf_signalling_info_per_service_create(
    char *nf_service_instance_id,
    OpenAPI_service_name_e service_name,
    bool is_avg_proc_time,
    float avg_proc_time,
    bool is_num_of_req,
    int num_of_req,
    bool is_num_of_req_unresp,
    int num_of_req_unresp,
    bool is_num_of_req_reject,
    int num_of_req_reject,
    bool is_num_of_red_messages,
    int num_of_red_messages,
    bool is_num_of_posterior_req,
    int num_of_posterior_req
)
{
    OpenAPI_nf_signalling_info_per_service_t *nf_signalling_info_per_service_local_var = ogs_malloc(sizeof(OpenAPI_nf_signalling_info_per_service_t));
    ogs_assert(nf_signalling_info_per_service_local_var);

    nf_signalling_info_per_service_local_var->nf_service_instance_id = nf_service_instance_id;
    nf_signalling_info_per_service_local_var->service_name = service_name;
    nf_signalling_info_per_service_local_var->is_avg_proc_time = is_avg_proc_time;
    nf_signalling_info_per_service_local_var->avg_proc_time = avg_proc_time;
    nf_signalling_info_per_service_local_var->is_num_of_req = is_num_of_req;
    nf_signalling_info_per_service_local_var->num_of_req = num_of_req;
    nf_signalling_info_per_service_local_var->is_num_of_req_unresp = is_num_of_req_unresp;
    nf_signalling_info_per_service_local_var->num_of_req_unresp = num_of_req_unresp;
    nf_signalling_info_per_service_local_var->is_num_of_req_reject = is_num_of_req_reject;
    nf_signalling_info_per_service_local_var->num_of_req_reject = num_of_req_reject;
    nf_signalling_info_per_service_local_var->is_num_of_red_messages = is_num_of_red_messages;
    nf_signalling_info_per_service_local_var->num_of_red_messages = num_of_red_messages;
    nf_signalling_info_per_service_local_var->is_num_of_posterior_req = is_num_of_posterior_req;
    nf_signalling_info_per_service_local_var->num_of_posterior_req = num_of_posterior_req;

    return nf_signalling_info_per_service_local_var;
}

void OpenAPI_nf_signalling_info_per_service_free(OpenAPI_nf_signalling_info_per_service_t *nf_signalling_info_per_service)
{
    OpenAPI_lnode_t *node = NULL;

    if (NULL == nf_signalling_info_per_service) {
        return;
    }
    if (nf_signalling_info_per_service->nf_service_instance_id) {
        ogs_free(nf_signalling_info_per_service->nf_service_instance_id);
        nf_signalling_info_per_service->nf_service_instance_id = NULL;
    }
    ogs_free(nf_signalling_info_per_service);
}

cJSON *OpenAPI_nf_signalling_info_per_service_convertToJSON(OpenAPI_nf_signalling_info_per_service_t *nf_signalling_info_per_service)
{
    cJSON *item = NULL;
    OpenAPI_lnode_t *node = NULL;

    if (nf_signalling_info_per_service == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed [NfSignallingInfoPerService]");
        return NULL;
    }

    item = cJSON_CreateObject();
    if (!nf_signalling_info_per_service->nf_service_instance_id) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed [nf_service_instance_id]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "nfServiceInstanceId", nf_signalling_info_per_service->nf_service_instance_id) == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed [nf_service_instance_id]");
        goto end;
    }

    if (nf_signalling_info_per_service->service_name == OpenAPI_service_name_NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed [service_name]");
        return NULL;
    }
    if (cJSON_AddStringToObject(item, "serviceName", OpenAPI_service_name_ToString(nf_signalling_info_per_service->service_name)) == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed [service_name]");
        goto end;
    }

    if (nf_signalling_info_per_service->is_avg_proc_time) {
    if (cJSON_AddNumberToObject(item, "avgProcTime", nf_signalling_info_per_service->avg_proc_time) == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed [avg_proc_time]");
        goto end;
    }
    }

    if (nf_signalling_info_per_service->is_num_of_req) {
    if (cJSON_AddNumberToObject(item, "numOfReq", nf_signalling_info_per_service->num_of_req) == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed [num_of_req]");
        goto end;
    }
    }

    if (nf_signalling_info_per_service->is_num_of_req_unresp) {
    if (cJSON_AddNumberToObject(item, "numOfReqUnresp", nf_signalling_info_per_service->num_of_req_unresp) == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed [num_of_req_unresp]");
        goto end;
    }
    }

    if (nf_signalling_info_per_service->is_num_of_req_reject) {
    if (cJSON_AddNumberToObject(item, "numOfReqReject", nf_signalling_info_per_service->num_of_req_reject) == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed [num_of_req_reject]");
        goto end;
    }
    }

    if (nf_signalling_info_per_service->is_num_of_red_messages) {
    if (cJSON_AddNumberToObject(item, "numOfRedMessages", nf_signalling_info_per_service->num_of_red_messages) == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed [num_of_red_messages]");
        goto end;
    }
    }

    if (nf_signalling_info_per_service->is_num_of_posterior_req) {
    if (cJSON_AddNumberToObject(item, "numOfPosteriorReq", nf_signalling_info_per_service->num_of_posterior_req) == NULL) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed [num_of_posterior_req]");
        goto end;
    }
    }

end:
    return item;
}

OpenAPI_nf_signalling_info_per_service_t *OpenAPI_nf_signalling_info_per_service_parseFromJSON(cJSON *nf_signalling_info_per_serviceJSON)
{
    OpenAPI_nf_signalling_info_per_service_t *nf_signalling_info_per_service_local_var = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *nf_service_instance_id = NULL;
    cJSON *service_name = NULL;
    OpenAPI_service_name_e service_nameVariable = 0;
    cJSON *avg_proc_time = NULL;
    cJSON *num_of_req = NULL;
    cJSON *num_of_req_unresp = NULL;
    cJSON *num_of_req_reject = NULL;
    cJSON *num_of_red_messages = NULL;
    cJSON *num_of_posterior_req = NULL;
    nf_service_instance_id = cJSON_GetObjectItemCaseSensitive(nf_signalling_info_per_serviceJSON, "nfServiceInstanceId");
    if (!nf_service_instance_id) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_parseFromJSON() failed [nf_service_instance_id]");
        goto end;
    }
    if (!cJSON_IsString(nf_service_instance_id)) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_parseFromJSON() failed [nf_service_instance_id]");
        goto end;
    }

    service_name = cJSON_GetObjectItemCaseSensitive(nf_signalling_info_per_serviceJSON, "serviceName");
    if (!service_name) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_parseFromJSON() failed [service_name]");
        goto end;
    }
    if (!cJSON_IsString(service_name)) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_parseFromJSON() failed [service_name]");
        goto end;
    }
    service_nameVariable = OpenAPI_service_name_FromString(service_name->valuestring);

    avg_proc_time = cJSON_GetObjectItemCaseSensitive(nf_signalling_info_per_serviceJSON, "avgProcTime");
    if (avg_proc_time) {
    if (!cJSON_IsNumber(avg_proc_time)) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_parseFromJSON() failed [avg_proc_time]");
        goto end;
    }
    }

    num_of_req = cJSON_GetObjectItemCaseSensitive(nf_signalling_info_per_serviceJSON, "numOfReq");
    if (num_of_req) {
    if (!cJSON_IsNumber(num_of_req)) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_parseFromJSON() failed [num_of_req]");
        goto end;
    }
    }

    num_of_req_unresp = cJSON_GetObjectItemCaseSensitive(nf_signalling_info_per_serviceJSON, "numOfReqUnresp");
    if (num_of_req_unresp) {
    if (!cJSON_IsNumber(num_of_req_unresp)) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_parseFromJSON() failed [num_of_req_unresp]");
        goto end;
    }
    }

    num_of_req_reject = cJSON_GetObjectItemCaseSensitive(nf_signalling_info_per_serviceJSON, "numOfReqReject");
    if (num_of_req_reject) {
    if (!cJSON_IsNumber(num_of_req_reject)) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_parseFromJSON() failed [num_of_req_reject]");
        goto end;
    }
    }

    num_of_red_messages = cJSON_GetObjectItemCaseSensitive(nf_signalling_info_per_serviceJSON, "numOfRedMessages");
    if (num_of_red_messages) {
    if (!cJSON_IsNumber(num_of_red_messages)) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_parseFromJSON() failed [num_of_red_messages]");
        goto end;
    }
    }

    num_of_posterior_req = cJSON_GetObjectItemCaseSensitive(nf_signalling_info_per_serviceJSON, "numOfPosteriorReq");
    if (num_of_posterior_req) {
    if (!cJSON_IsNumber(num_of_posterior_req)) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_parseFromJSON() failed [num_of_posterior_req]");
        goto end;
    }
    }

    nf_signalling_info_per_service_local_var = OpenAPI_nf_signalling_info_per_service_create (
        ogs_strdup(nf_service_instance_id->valuestring),
        service_nameVariable,
        avg_proc_time ? true : false,
        avg_proc_time ? avg_proc_time->valuedouble : 0,
        num_of_req ? true : false,
        num_of_req ? num_of_req->valuedouble : 0,
        num_of_req_unresp ? true : false,
        num_of_req_unresp ? num_of_req_unresp->valuedouble : 0,
        num_of_req_reject ? true : false,
        num_of_req_reject ? num_of_req_reject->valuedouble : 0,
        num_of_red_messages ? true : false,
        num_of_red_messages ? num_of_red_messages->valuedouble : 0,
        num_of_posterior_req ? true : false,
        num_of_posterior_req ? num_of_posterior_req->valuedouble : 0
    );

    return nf_signalling_info_per_service_local_var;
end:
    return NULL;
}

OpenAPI_nf_signalling_info_per_service_t *OpenAPI_nf_signalling_info_per_service_copy(OpenAPI_nf_signalling_info_per_service_t *dst, OpenAPI_nf_signalling_info_per_service_t *src)
{
    cJSON *item = NULL;
    char *content = NULL;

    ogs_assert(src);
    item = OpenAPI_nf_signalling_info_per_service_convertToJSON(src);
    if (!item) {
        ogs_error("OpenAPI_nf_signalling_info_per_service_convertToJSON() failed");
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

    OpenAPI_nf_signalling_info_per_service_free(dst);
    dst = OpenAPI_nf_signalling_info_per_service_parseFromJSON(item);
    cJSON_Delete(item);

    return dst;
}

