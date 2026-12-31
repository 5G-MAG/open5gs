/*
 * 5G-MAG Reference Tools
 *
 * This file is part of Open5GS.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "context.h"
#include "sbi-path.h"
#include "mbs-group.h"
#include "pp-data.h"

static OGS_POOL(udm_mbs_group_pool, udm_mbs_group_t);

void udm_mbs_group_init(void)
{
    ogs_pool_init(&udm_mbs_group_pool, ogs_app()->pool.sess);
}

void udm_mbs_group_final(void)
{
    udm_mbs_group_config_clear(udm_mbs_group_config());
    ogs_pool_final(&udm_mbs_group_pool);
}

static udm_mbs_group_t *group_add(const char *ext_group_id, const char *method, const udm_mbs_group_nudr_request_t *nudr)
{
    udm_mbs_group_t *group = NULL;

    ogs_pool_id_calloc(&udm_mbs_group_pool, &group);
    if (!group) {
        ogs_error("Maximum number of 5G MBS Group requests [%d] reached", (int)ogs_pool_size(&udm_mbs_group_pool));
        return NULL;
    }
    group->sbi.type = OGS_SBI_OBJ_BASE;
    group->ext_group_id = ogs_strdup(ext_group_id);
    group->method = ogs_strdup(method);
    group->nudr.method = nudr->method;
    group->nudr.content_type = nudr->content_type;
    group->nudr.content = nudr->content ? ogs_strdup(nudr->content) : NULL;
    return group;
}

static void group_remove(udm_mbs_group_t *group)
{
    ogs_assert(group);
    if (ogs_list_count(&group->sbi.xact_list))
        ogs_error("5G MBS Group transaction [%d]", ogs_list_count(&group->sbi.xact_list));
    ogs_sbi_object_free(&group->sbi);
    if (group->ext_group_id) ogs_free(group->ext_group_id);
    if (group->method) ogs_free(group->method);
    udm_mbs_group_nudr_request_clear(&group->nudr);
    if (group->pp) {
        udm_pp_data_plan_clear(group->pp);
        ogs_free(group->pp);
    }
    ogs_pool_id_free(&udm_mbs_group_pool, group);
}

udm_mbs_group_t *udm_mbs_group_find_by_id(ogs_pool_id_t id)
{
    return ogs_pool_find_by_id(&udm_mbs_group_pool, id);
}

/* ---------------------------------------------------------------- the answers */

char *udm_mbs_group_problem_json(const ogs_sbi_message_t *message, const udm_mbs_group_answer_t *answer)
{
    OpenAPI_problem_details_t problem;
    OpenAPI_invalid_param_t invalid_param;
    OpenAPI_list_t *invalid_params = NULL;
    cJSON *item;
    char *json;

    ogs_assert(answer);
    memset(&problem, 0, sizeof(problem));
    if (message && message->h.service.name && message->h.api.version)
        problem.type = ogs_msprintf("/%s/%s", message->h.service.name, message->h.api.version);
    problem.is_status = true;
    problem.status = answer->status;
    problem.title = (char *)answer->title;
    problem.cause = (char *)answer->cause;
    if (answer->invalid_param) {
        memset(&invalid_param, 0, sizeof(invalid_param));
        invalid_param.param = answer->invalid_param;
        invalid_params = OpenAPI_list_create();
        ogs_assert(invalid_params);
        OpenAPI_list_add(invalid_params, &invalid_param);
        problem.invalid_params = invalid_params;
    }
    item = OpenAPI_problem_details_convertToJSON(&problem);
    ogs_assert(item);
    json = cJSON_PrintUnformatted(item);
    cJSON_Delete(item);
    if (invalid_params) OpenAPI_list_free(invalid_params);
    if (problem.type) ogs_free(problem.type);
    return json;
}

static void send_answer(ogs_sbi_stream_t *stream, const ogs_sbi_message_t *message, udm_mbs_group_answer_t *answer)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_assert(response);
    response->status = answer->status;
    if (answer->status >= 300) {
        response->http.content = udm_mbs_group_problem_json(message, answer);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PROBLEM_TYPE);
    } else if (answer->content) {
        response->http.content = answer->content;
        answer->content = NULL;
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    if (response->http.content) response->http.content_length = strlen(response->http.content);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

/* ---------------------------------------------------------------- the request to the UDR */

static ogs_sbi_request_t *build_nudr_request(udm_mbs_group_t *group, void *data)
{
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;

    ogs_assert(group);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)group->nudr.method;
    message.h.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTION_DATA;
    if (group->pp && group->pp_action == UDM_PP_DATA_UPDATE) {
        /* a step of the update of pp-data: PATCH of the pp-data of one target */
        message.h.method = (char *)OGS_SBI_HTTP_METHOD_PATCH;
        message.h.resource.component[1] = (char *)udm_pp_data_item_ue_id(group->pp);
        message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_PP_DATA;
    } else {
        if (group->pp) message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
        message.h.resource.component[1] = (char *)"group-data";
        message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_MBS_GROUP_MEMBERSHIP;
        message.h.resource.component[3] = group->pp ? group->pp->group_id : group->ext_group_id;
    }

    request = ogs_sbi_build_request(&message);
    ogs_assert(request);

    if (group->pp && group->pp_action == UDM_PP_DATA_UPDATE) {
        request->http.content = ogs_strdup(udm_pp_data_item_patch(group->pp));
        ogs_assert(request->http.content);
        request->http.content_length = strlen(request->http.content);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PATCH_TYPE);
        return request;
    }

    /* the body is the JSON that udm_mbs_group_pp_request() made, as it is */
    if (group->nudr.content) {
        request->http.content = ogs_strdup(group->nudr.content);
        ogs_assert(request->http.content);
        request->http.content_length = strlen(request->http.content);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, group->nudr.content_type);
    }
    return request;
}

/*
 * The request of the NF service consumer on .../nudm-pp/v1/mbs-group-membership/{extGroupId}: PUT creates the 5G MBS Group, PATCH
 * modifies it, DELETE deletes it and GET gives it. What cannot be accepted is answered here, the rest goes to the UDR.
 * Basis: 3GPP TS 29.503 V19.7.0, clauses 6.5.3.5.2 and 6.5.3.5.3.
 */
bool udm_nudm_pp_handle_mbs_group(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request, ogs_sbi_message_t *message)
{
    udm_mbs_group_nudr_request_t nudr;
    udm_mbs_group_answer_t answer;
    udm_mbs_group_t *group;
    const char *af_id = NULL;

    ogs_assert(stream && request && message);
    memset(&answer, 0, sizeof(answer));

    if (!message->h.resource.component[1] || message->h.resource.component[2]) {
        answer.status = OGS_SBI_HTTP_STATUS_NOT_FOUND;
        answer.title = "Unknown resource";
        send_answer(stream, message, &answer);
        return true;
    }
    af_id = ogs_hash_get(request->http.params, "af-id", OGS_HASH_KEY_STRING);

    if (!udm_mbs_group_pp_request(udm_mbs_group_config(), message->h.method, message->h.resource.component[1],
                message->http.content_type, request->http.content, af_id, &nudr, &answer)) {
        send_answer(stream, message, &answer);
        udm_mbs_group_answer_clear(&answer);
        return true;
    }

    group = group_add(message->h.resource.component[1], message->h.method, &nudr);
    udm_mbs_group_nudr_request_clear(&nudr);
    if (!group) {
        answer.status = OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE;
        answer.title = "No memory for the request";
        send_answer(stream, message, &answer);
        return true;
    }
    if (udm_mbs_group_sbi_discover_and_send(OpenAPI_service_name_nudr_dr, NULL, build_nudr_request, group, stream,
                UDM_SBI_NO_STATE, NULL) != OGS_OK) {
        /* the stream is answered by udm_mbs_group_sbi_discover_and_send() */
        group_remove(group);
    }
    return true;
}

/* ---------------------------------------------------------------- the update of pp-data */

/* The action of the update: the next request to the UDR, or the answer (and the end of the request) */
static void pp_data_do(udm_mbs_group_t *group, ogs_sbi_stream_t *stream, udm_pp_data_action_e action,
        udm_mbs_group_answer_t *answer)
{
    ogs_sbi_message_t message;

    if (action == UDM_PP_DATA_ANSWER) {
        memset(&message, 0, sizeof(message));
        message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_pp);
        message.h.api.version = (char *)OGS_SBI_API_V1;
        send_answer(stream, &message, answer);
        udm_mbs_group_answer_clear(answer);
        group_remove(group);
        return;
    }
    group->pp_action = action;
    if (udm_mbs_group_sbi_discover_and_send(OpenAPI_service_name_nudr_dr, NULL, build_nudr_request, group, stream,
                UDM_SBI_NO_STATE, NULL) != OGS_OK) {
        /* the stream is answered by udm_mbs_group_sbi_discover_and_send() */
        group_remove(group);
    }
}

/* The response of the UDR to the read of the group or to the update of one target: the next action */
static void pp_data_step(udm_mbs_group_t *group, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    udm_mbs_group_answer_t answer;
    udm_pp_data_action_e action;

    memset(&answer, 0, sizeof(answer));
    if (group->pp_action == UDM_PP_DATA_READ_GROUP)
        action = udm_pp_data_group_read(group->pp, response->status, response->http.content, &answer);
    else
        action = udm_pp_data_updated(group->pp, response->status, response->http.content, &answer);
    pp_data_do(group, stream, action, &answer);
}

/*
 * The request of the NF service consumer on .../nudm-pp/v1/{ueId}/pp-data: what cannot be accepted is answered here, the rest is
 * made into requests to the UDR (one for a UE, a read of the group and one per target for a group).
 * Basis: 3GPP TS 29.503 V19.7.0, clauses 5.6.2.2.2 and 6.5.3.2.3.1.
 */
bool udm_nudm_pp_handle_pp_data(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request, ogs_sbi_message_t *message)
{
    udm_mbs_group_nudr_request_t no_request;
    udm_mbs_group_answer_t answer;
    udm_pp_data_plan_t plan;
    udm_mbs_group_t *group;
    const char *af_id;

    ogs_assert(stream && request && message);
    memset(&answer, 0, sizeof(answer));
    memset(&no_request, 0, sizeof(no_request));

    af_id = ogs_hash_get(request->http.params, "af-instance-id", OGS_HASH_KEY_STRING);
    if (!udm_pp_data_request(udm_mbs_group_config(), message->h.method, message->h.resource.component[0],
                message->http.content_type, request->http.content, af_id, &plan, &answer)) {
        send_answer(stream, message, &answer);
        udm_mbs_group_answer_clear(&answer);
        return true;
    }

    group = group_add(message->h.resource.component[0], message->h.method, &no_request);
    if (!group) {
        udm_pp_data_plan_clear(&plan);
        answer.status = OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE;
        answer.title = "No memory for the request";
        send_answer(stream, message, &answer);
        return true;
    }
    group->pp = ogs_malloc(sizeof(plan));
    ogs_assert(group->pp);
    *group->pp = plan;
    pp_data_do(group, stream, udm_pp_data_first(group->pp, &answer), &answer);
    return true;
}

/*
 * The response of the UDR: its status and body give the response to the NF service consumer, on the stream of its request.
 * Basis: 3GPP TS 29.503 V19.7.0, clauses 5.6.2.2.6, 5.6.2.3.4, 5.6.2.4.4 and 5.6.2.5.4.
 */
bool udm_nudr_dr_handle_mbs_group_response(ogs_pool_id_t xact_id, ogs_sbi_response_t *response)
{
    ogs_sbi_xact_t *xact = NULL;
    ogs_sbi_stream_t *stream = NULL;
    ogs_sbi_message_t message;
    udm_mbs_group_t *group = NULL;
    udm_mbs_group_answer_t answer;
    ogs_pool_id_t group_id, stream_id;

    ogs_assert(xact_id >= OGS_MIN_POOL_ID && xact_id <= OGS_MAX_POOL_ID);
    ogs_assert(response);

    xact = ogs_sbi_xact_find_by_id(xact_id);
    if (!xact) {
        /* CLIENT_WAIT timer could remove SBI transaction before receiving SBI message */
        ogs_error("SBI transaction has already been removed [%d]", xact_id);
        return false;
    }
    group_id = xact->sbi_object_id;
    stream_id = xact->assoc_stream_id;
    ogs_sbi_xact_remove(xact);

    group = udm_mbs_group_find_by_id(group_id);
    if (!group) {
        ogs_error("5G MBS Group request has already been removed");
        return false;
    }
    stream = (stream_id >= OGS_MIN_POOL_ID && stream_id <= OGS_MAX_POOL_ID) ? ogs_sbi_stream_find_by_id(stream_id) : NULL;
    if (!stream) {
        ogs_error("STREAM has already been removed [%d]", stream_id);
        group_remove(group);
        return false;
    }

    memset(&answer, 0, sizeof(answer));
    if (group->pp) {
        pp_data_step(group, stream, response);
        return true;
    }
    udm_mbs_group_pp_response(group->method, response->status, response->http.content, &answer);

    memset(&message, 0, sizeof(message));
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_pp);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    send_answer(stream, &message, &answer);
    udm_mbs_group_answer_clear(&answer);
    group_remove(group);
    return true;
}
