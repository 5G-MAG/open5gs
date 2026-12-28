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

#include "txn.h"
#include "event.h"
#include "mb-smf.h"
#include "resource.h"
#include "sbi-path.h"

static OGS_POOL(nef_txn_pool, nef_txn_t);
static OGS_LIST(nef_txn_list);

static ogs_sbi_request_t *build_request(nef_request_t *request, void *data);
static void answer_timer_expired(void *data);
static void no_answer(ogs_pool_id_t id);
static void give_answer(nef_txn_t *txn, nef_answer_t *answer);
static void forget_answer(nef_txn_t *txn, nef_answer_t *answer);

void nef_txn_init(void)
{
    ogs_pool_init(&nef_txn_pool, ogs_global_conf()->max.ue);
    ogs_list_init(&nef_txn_list);
}

void nef_txn_final(void)
{
    nef_txn_t *txn = NULL, *next_txn = NULL;

    ogs_list_for_each_safe(&nef_txn_list, next_txn, txn) {
        if (txn->resource)
            nef_resource_abandon(txn->resource);
        txn->resource = NULL;
        nef_txn_remove(txn);
    }

    ogs_pool_final(&nef_txn_pool);
}

nef_txn_t *nef_txn_add(ogs_pool_id_t stream_id)
{
    nef_txn_t *txn = NULL;

    ogs_pool_id_calloc(&nef_txn_pool, &txn);
    if (!txn) {
        ogs_error("Too many transactions [%d]",
                (int)ogs_global_conf()->max.ue);
        return NULL;
    }

    txn->stream_id = stream_id;
    txn->state = cJSON_CreateObject();
    ogs_assert(txn->state);
    txn->t_answer = ogs_timer_add(ogs_app()->timer_mgr,
            answer_timer_expired, OGS_UINT_TO_POINTER(txn->id));
    ogs_assert(txn->t_answer);

    ogs_list_add(&nef_txn_list, &txn->sbi);

    return txn;
}

void nef_txn_remove(nef_txn_t *txn)
{
    nef_resource_t *resource = NULL;

    ogs_assert(txn);

    ogs_list_remove(&nef_txn_list, &txn->sbi);

    ogs_sbi_xact_remove_all(&txn->sbi);
    ogs_sbi_object_free(&txn->sbi);
    ogs_timer_delete(txn->t_answer);

    ogs_free(txn->variable);
    ogs_free(txn->af_id);
    ogs_free(txn->client_id);
    cJSON_Delete(txn->body);
    cJSON_Delete(txn->state);
    cJSON_Delete(txn->error);

    resource = txn->resource;
    ogs_pool_id_free(&nef_txn_pool, txn);

    if (resource)
        nef_resource_unlock(resource);
}

/* === Requests to other NFs ================================================ */

void nef_txn_send(nef_txn_t *txn, nef_request_t *request, nef_next_f next)
{
    ogs_sbi_discovery_option_t *option = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_xact_t *xact = NULL;

    ogs_assert(txn);
    ogs_assert(request);
    ogs_assert(next);

    txn->next = next;
    ogs_timer_start(txn->t_answer,
            ogs_local_conf()->time.message.sbi.client_wait_duration +
                ogs_time_from_sec(1));

    if (request->uri && !nef_nf_client(request->uri)) {
        cJSON_Delete(request->body);
        no_answer(txn->id);
        return;
    }

    option = ogs_sbi_discovery_option_new();
    ogs_assert(option);
    if (request->nf_instance_id) {
        ogs_sbi_discovery_option_set_target_nf_instance_id(
                option, (char *)request->nf_instance_id);
        nf_instance =
            ogs_sbi_nf_instance_find((char *)request->nf_instance_id);
    } else if (ogs_sbi_service_name_to_nf_type(request->service_name) ==
            OpenAPI_nf_type_MB_SMF)
        nef_mb_smf_set_factors(txn, option);
    if (request->tai)
        ogs_sbi_discovery_option_set_tai(option, (ogs_5gs_tai_t *)request->tai);

    /* the answer of another service must not choose the producer of this one */
    if (txn->sbi.service_name_array[request->service_name].nf_instance_id) {
        ogs_free(txn->sbi.
                service_name_array[request->service_name].nf_instance_id);
        txn->sbi.service_name_array[request->service_name].nf_instance_id =
            NULL;
    }
    if (nf_instance)
        OGS_SBI_SETUP_NF_INSTANCE(
                txn->sbi.service_name_array[request->service_name],
                nf_instance);

    xact = ogs_sbi_xact_add(txn->id, &txn->sbi, request->service_name, option,
            (ogs_sbi_build_f)build_request, request, NULL);
    if (!xact) {
        no_answer(txn->id);
        return;
    }

    if (ogs_sbi_discover_and_send(xact) != OGS_OK) {
        ogs_error("Cannot send %s to %s", request->method,
                OpenAPI_service_name_ToString(request->service_name));
        no_answer(txn->id);
    }
}

void nef_send_and_forget(nef_request_t *request)
{
    nef_txn_t *txn = nef_txn_add(OGS_INVALID_POOL_ID);

    if (!txn) {
        cJSON_Delete(request->body);
        return;
    }

    nef_txn_send(txn, request, forget_answer);
}

static void forget_answer(nef_txn_t *txn, nef_answer_t *answer)
{
    if (!NEF_IS_SUCCESS(answer->status))
        ogs_warn("The other NF did not do what was asked [%d]", answer->status);

    nef_txn_remove(txn);
}

static ogs_sbi_request_t *build_request(nef_request_t *from, void *data)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();
    int i;

    ogs_assert(request);

    request->h.method = ogs_strdup(from->method);
    if (from->uri) {
        request->h.uri = ogs_strdup(from->uri);
    } else {
        request->h.service.name = ogs_strdup(
                OpenAPI_service_name_ToString(from->service_name));
        request->h.api.version = ogs_strdup(
                from->service_name == OpenAPI_service_name_nudm_sdm ?
                    OGS_SBI_API_V2 : OGS_SBI_API_V1);
        for (i = 0; i < NEF_MAX_NUM_OF_COMPONENT && from->component[i]; i++)
            request->h.resource.component[i] = ogs_strdup(from->component[i]);
    }

    for (i = 0; i < NEF_MAX_NUM_OF_PARAM && from->param[i].name; i++)
        ogs_sbi_header_set(request->http.params,
                from->param[i].name, from->param[i].value);

    ogs_sbi_header_set(request->http.headers, OGS_SBI_ACCEPT,
            OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);
    /*
     * TS 29.500 V19.7.1 clause 5.2.2.2: “This header should be included in every HTTP/2 request sent over any SBI”
     */
    ogs_sbi_header_set(request->http.headers, OGS_SBI_USER_AGENT,
            OpenAPI_nf_type_ToString(OpenAPI_nf_type_NEF));
    if (from->routing_binding)
        ogs_sbi_header_set(request->http.headers,
                OGS_SBI_CUSTOM_ROUTING_BINDING, from->routing_binding);
    if (from->body) {
        request->http.content = cJSON_PrintUnformatted(from->body);
        ogs_assert(request->http.content);
        request->http.content_length = strlen(request->http.content);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE,
                from->content_type ?
                    from->content_type : OGS_SBI_CONTENT_JSON_TYPE);
        cJSON_Delete(from->body);
        from->body = NULL;
    }

    return request;
}

/* === Their answers ======================================================== */

/*
 * The first Binding Indication of a response, without what a Routing Binding Indication does not have: TS 29.500 V19.7.1 clause 5.2.3.2.5
 */
static char *routing_binding_from(const char *indication)
{
    static const char *names[] = {
        "bl", "nfinst", "nfset", "nfservinst", "nfserviceset", "backupamfinst", "backupnf",
    };
    char *value = NULL;
    const char *end = NULL;
    int i;

    for (; indication && *indication && *indication != ','; indication = end) {
        bool is_quoted = false;
        size_t length;

        indication += strspn(indication, "; \t");
        for (end = indication; *end && (is_quoted || (*end != ';' && *end != ',')); end++)
            if (*end == '"')
                is_quoted = !is_quoted;
        length = strcspn(indication, "=");
        for (i = 0; i < OGS_ARRAY_SIZE(names); i++)
            if (length == strlen(names[i]) && !ogs_strncasecmp(indication, names[i], length))
                break;
        /* the level is the first one */
        if (i == OGS_ARRAY_SIZE(names) || !value != !i)
            continue;
        value = ogs_mstrcatf(value, "%s%.*s", value ? "; " : "", (int)(end - indication), indication);
        ogs_assert(value);
    }
    /* a level needs the entity that it is about */
    if (value && !strchr(value, ';')) {
        ogs_free(value);
        value = NULL;
    }
    return value;
}

void nef_txn_handle_response(
        ogs_pool_id_t xact_id, ogs_sbi_response_t *response)
{
    ogs_sbi_xact_t *xact = ogs_sbi_xact_find_by_id(xact_id);
    nef_answer_t answer;
    nef_txn_t *txn = NULL;
    char *binding = NULL;

    ogs_assert(response);

    if (!xact) {
        ogs_error("SBI transaction has already been removed [%d]", xact_id);
        return;
    }

    txn = (nef_txn_t *)xact->sbi_object;

    memset(&answer, 0, sizeof(answer));
    answer.status = response->status;
    answer.location = ogs_sbi_header_get(
            response->http.headers, OGS_SBI_LOCATION);
    answer.nf_instance_id =
        txn->sbi.service_name_array[xact->service_name].nf_instance_id;
    binding = routing_binding_from(ogs_sbi_header_get(
                response->http.headers, OGS_SBI_CUSTOM_BINDING));
    answer.binding = binding;
    if (response->http.content)
        answer.json = cJSON_ParseWithLength(
                response->http.content, response->http.content_length);

    ogs_sbi_xact_remove(xact);
    give_answer(txn, &answer);
    cJSON_Delete(answer.json);
    ogs_free(binding);
}

void nef_txn_handle_discovery(
        ogs_pool_id_t xact_id, ogs_sbi_message_t *message)
{
    ogs_sbi_xact_t *xact = ogs_sbi_xact_find_by_id(xact_id);
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_pool_id_t txn_id;

    if (!xact) {
        ogs_error("SBI transaction has already been removed [%d]", xact_id);
        return;
    }
    txn_id = ((nef_txn_t *)xact->sbi_object)->id;

    if (message->res_status == OGS_SBI_HTTP_STATUS_OK &&
        message->SearchResult && message->SearchResult->nf_instances) {
        ogs_nnrf_disc_handle_nf_discover_search_result(message->SearchResult);
        nf_instance = ogs_sbi_nf_instance_find_by_discovery_param(
                ogs_sbi_service_name_to_nf_type(xact->service_name),
                xact->requester_nf_type, xact->discovery_option);
    }

    if (!nf_instance) {
        ogs_error("(NF discover) No NF offers [%s]",
                OpenAPI_service_name_ToString(xact->service_name));
        no_answer(txn_id);
        return;
    }

    OGS_SBI_SETUP_NF_INSTANCE(
            xact->sbi_object->service_name_array[xact->service_name],
            nf_instance);

    /* the library removes the xact if it cannot send it */
    if (!ogs_sbi_send_request_to_nf_instance(nf_instance, xact))
        no_answer(txn_id);
}

void nef_txn_handle_no_response(ogs_pool_id_t xact_id)
{
    ogs_sbi_xact_t *xact = ogs_sbi_xact_find_by_id(xact_id);

    if (!xact) {
        ogs_error("SBI transaction has already been removed [%d]", xact_id);
        return;
    }

    ogs_error("No answer of [%s]",
            OpenAPI_service_name_ToString(xact->service_name));
    no_answer(((nef_txn_t *)xact->sbi_object)->id);
}

/* Later than the timer of the library, that has none when a request through the SCP is lost. */
static void answer_timer_expired(void *data)
{
    nef_event_send_timer(no_answer, OGS_POINTER_TO_UINT(data));
}

static void no_answer(ogs_pool_id_t id)
{
    nef_txn_t *txn = ogs_pool_find_by_id(&nef_txn_pool, id);
    nef_answer_t answer;

    if (!txn || !txn->next) return;

    ogs_sbi_xact_remove_all(&txn->sbi);
    memset(&answer, 0, sizeof(answer));
    give_answer(txn, &answer);
}

static void give_answer(nef_txn_t *txn, nef_answer_t *answer)
{
    nef_next_f next = txn->next;

    ogs_timer_stop(txn->t_answer);
    txn->next = NULL;
    if (next)
        next(txn, answer);
}

/* === The response ========================================================= */

static bool send_response(nef_txn_t *txn, int status,
        cJSON *body, const char *content_type, const char *location);
static bool send_content(nef_txn_t *txn, int status, void *content,
        size_t length, const char *content_type, const char *location);

bool nef_txn_respond(nef_txn_t *txn,
        int status, cJSON *body, const char *location)
{
    return send_response(txn, status, body,
            OGS_SBI_CONTENT_JSON_TYPE, location);
}

bool nef_txn_respond_problem(nef_txn_t *txn, int status, cJSON *problem)
{
    return send_response(txn, status, problem,
            OGS_SBI_CONTENT_PROBLEM_TYPE, NULL);
}

static bool send_response(nef_txn_t *txn, int status,
        cJSON *body, const char *content_type, const char *location)
{
    char *content = NULL;

    if (body) {
        content = cJSON_PrintUnformatted(body);
        ogs_assert(content);
        cJSON_Delete(body);
    }

    return send_content(txn, status, content,
            content ? strlen(content) : 0, content_type, location);
}

bool nef_txn_respond_content(nef_txn_t *txn,
        void *content, size_t length, const char *content_type)
{
    return send_content(txn,
            OGS_SBI_HTTP_STATUS_OK, content, length, content_type, NULL);
}

static bool send_content(nef_txn_t *txn, int status, void *content,
        size_t length, const char *content_type, const char *location)
{
    ogs_sbi_stream_t *stream = NULL;
    ogs_sbi_response_t *response = NULL;

    if (txn->stream_id >= OGS_MIN_POOL_ID && txn->stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(txn->stream_id);
    txn->stream_id = OGS_INVALID_POOL_ID;
    if (!stream) {
        ogs_free(content);
        return false;
    }

    response = ogs_sbi_response_new();
    ogs_assert(response);
    response->status = status;
    if (location)
        ogs_sbi_header_set(response->http.headers, OGS_SBI_LOCATION, location);
    if (content) {
        response->http.content = content;
        response->http.content_length = length;
        ogs_sbi_header_set(response->http.headers,
                OGS_SBI_CONTENT_TYPE, content_type);
    }

    return ogs_sbi_server_send_response(stream, response);
}

void nef_txn_finish(nef_txn_t *txn, int status, cJSON *body)
{
    nef_txn_respond(txn, status, body, NULL);
    nef_txn_remove(txn);
}

void nef_txn_fail(nef_txn_t *txn,
        int status, const char *cause, const char *detail)
{
    nef_txn_respond_problem(txn, status, nef_problem(status, cause, detail));
    nef_txn_remove(txn);
}

void nef_txn_fail_param(nef_txn_t *txn, int status, const char *cause,
        const char *param, const char *reason)
{
    cJSON *problem = nef_problem(status, cause, NULL);
    cJSON *invalid_param = cJSON_CreateObject();

    cJSON_AddStringToObject(invalid_param, "param", param);
    cJSON_AddStringToObject(invalid_param, "reason", reason);
    cJSON_AddItemToArray(
            cJSON_AddArrayToObject(problem, "invalidParams"), invalid_param);

    nef_txn_respond_problem(txn, status, problem);
    nef_txn_remove(txn);
}

void nef_txn_fail_schema(nef_txn_t *txn, const nef_schema_error_t *error)
{
    nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            error->missing ? "MANDATORY_IE_MISSING" :
            error->mandatory ? "MANDATORY_IE_INCORRECT" :
                "OPTIONAL_IE_INCORRECT",
            error->pointer, error->reason);
}

cJSON *nef_problem(int status, const char *cause, const char *detail)
{
    cJSON *problem = cJSON_CreateObject();

    ogs_assert(problem);
    cJSON_AddNumberToObject(problem, "status", status);
    if (detail)
        cJSON_AddStringToObject(problem, "detail", detail);
    if (cause)
        cJSON_AddStringToObject(problem, "cause", cause);

    return problem;
}
