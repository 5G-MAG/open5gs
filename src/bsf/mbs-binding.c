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

#include "mbs-binding.h"

typedef struct mbs_binding_s {
    ogs_lnode_t lnode;
    char *id;
    ogs_sbi_mbs_session_key_t key;
    cJSON *doc;                 /* PcfMbsBinding, as in the answers */
    ogs_time_t recovery_time;   /* of the PCF, 0 if it did not give it */
} mbs_binding_t;

static OGS_LIST(mbs_binding_list);
static uint32_t mbs_binding_seq;

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, int status, const char *cause, const char *detail)
{
    ogs_error("Request on a PCF for an MBS session binding is rejected [%d:%s] %s", status, cause ? cause : "", detail);
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, recvmsg, "MBS session binding request is not accepted", detail, cause));
}

static void binding_remove(mbs_binding_t *binding)
{
    ogs_list_remove(&mbs_binding_list, binding);
    ogs_sbi_mbs_session_key_free(&binding->key);
    cJSON_Delete(binding->doc);
    ogs_free(binding->id);
    ogs_free(binding);
}

void bsf_mbs_bindings_final(void)
{
    mbs_binding_t *binding = NULL, *next = NULL;

    ogs_list_for_each_safe(&mbs_binding_list, next, binding)
        binding_remove(binding);
}

/* pcfFqdn, pcfIpEndPoints and pcfId, that can be in a registration and in an update */
static bool valid_pcf(const cJSON *body)
{
    const cJSON *fqdn = ogs_sbi_json_get(body, "pcfFqdn"), *end_points = ogs_sbi_json_get(body, "pcfIpEndPoints");
    const cJSON *id = ogs_sbi_json_get(body, "pcfId"), *end_point = NULL;

    if ((fqdn && (!cJSON_IsString(fqdn) || !*fqdn->valuestring)) || (id && !cJSON_IsString(id)) ||
        (end_points && (!cJSON_IsArray(end_points) || !cJSON_GetArraySize(end_points))))
        return false;
    cJSON_ArrayForEach(end_point, end_points)
        if (!ogs_sbi_json_get_string(end_point, "ipv4Address") && !ogs_sbi_json_get_string(end_point, "ipv6Address"))
            return false;
    return true;
}

/* TS 23.527 V19.5.0 clause 6.4.2: a newer recovery timestamp of the same PCF tells that it restarted and lost what it had */
static void remove_lost(const char *pcf_id, ogs_time_t recovery_time)
{
    mbs_binding_t *binding = NULL, *next = NULL;

    ogs_list_for_each_safe(&mbs_binding_list, next, binding) {
        const char *id = ogs_sbi_json_get_string(binding->doc, "pcfId");

        if (id && !strcmp(id, pcf_id) && binding->recovery_time && binding->recovery_time < recovery_time) {
            ogs_warn("The PCF [%s] restarted: its MBS session binding [%s] is removed", pcf_id, binding->id);
            binding_remove(binding);
        }
    }
}

/* MbsExtProblemDetails: the FQDN of the PCF that is registered, or its IP end points (TS 29.521 V19.7.0 clause 4.2.2.4) */
static void send_existing(ogs_sbi_stream_t *stream, const mbs_binding_t *binding)
{
    const cJSON *fqdn = ogs_sbi_json_get(binding->doc, "pcfFqdn"), *end_points = ogs_sbi_json_get(binding->doc, "pcfIpEndPoints");
    cJSON *body = cJSON_CreateObject();

    ogs_assert(body);
    cJSON_AddStringToObject(body, "title", "The MBS session has a PCF");
    cJSON_AddNumberToObject(body, "status", OGS_SBI_HTTP_STATUS_FORBIDDEN);
    cJSON_AddStringToObject(body, "cause", "EXISTING_BINDING_INFO_FOUND");
    if (fqdn)
        cJSON_AddItemToObject(body, "pcfFqdn", cJSON_Duplicate(fqdn, 1));
    else
        cJSON_AddItemToObject(body, "pcfIpEndPoints", cJSON_Duplicate(end_points, 1));
    ogs_assert(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_FORBIDDEN, OGS_SBI_CONTENT_PROBLEM_TYPE, NULL, body));
    cJSON_Delete(body);
}

/* The representation of the resource. suppFeat is there if the consumer negotiates: no feature of table 5.8-1 is for these bindings. */
static cJSON *representation(const mbs_binding_t *binding, bool negotiates)
{
    cJSON *doc = cJSON_Duplicate(binding->doc, 1);

    ogs_assert(doc);
    if (negotiates)
        ogs_sbi_json_set(doc, "suppFeat", cJSON_CreateString("0"));
    return doc;
}

static cJSON *parse_body(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content)
{
    cJSON *body = content ? cJSON_Parse(content) : NULL;

    if (cJSON_IsObject(body))
        return body;
    cJSON_Delete(body);
    send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MSG_FORMAT", "The body is not a JSON object");
    return NULL;
}

/* TS 29.521 V19.7.0 clause 4.2.2.4 */
static void register_binding(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *content)
{
    static const char *const kept[] = { "mbsSessionId", "pcfFqdn", "pcfIpEndPoints", "pcfId", "pcfSetId", "bindLevel" };
    cJSON *body = parse_body(stream, recvmsg, content), *doc;
    const cJSON *recovery;
    mbs_binding_t *binding = NULL;
    ogs_sbi_mbs_session_key_t key;
    ogs_time_t recovery_time = 0;
    ogs_sbi_header_t header;
    char *location;
    int i;

    if (!body)
        return;
    memset(&key, 0, sizeof(key));
    recovery = ogs_sbi_json_get(body, "recoveryTime");
    if (!ogs_sbi_json_get(body, "mbsSessionId")) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_MISSING", "No [mbsSessionId]");
    } else if (!ogs_sbi_json_get(body, "pcfFqdn") && !ogs_sbi_json_get(body, "pcfIpEndPoints")) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_MISSING", "Neither [pcfFqdn] nor [pcfIpEndPoints]");
    } else if (!valid_pcf(body) ||
            (recovery && (!cJSON_IsString(recovery) || !ogs_sbi_time_from_string(&recovery_time, recovery->valuestring)))) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "OPTIONAL_IE_INCORRECT", "Invalid [pcfFqdn], [pcfIpEndPoints], [pcfId] or [recoveryTime]");
    } else if (!ogs_sbi_mbs_session_key_parse(&key, ogs_sbi_json_get(body, "mbsSessionId"))) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_IE_INCORRECT", "Invalid [mbsSessionId]");
    }
    if (!key.tmgi && !key.ssm) {
        cJSON_Delete(body);
        return;
    }

    if (recovery_time && ogs_sbi_json_get(body, "pcfId"))
        remove_lost(ogs_sbi_json_get_string(body, "pcfId"), recovery_time);
    ogs_list_for_each(&mbs_binding_list, binding) {
        if (ogs_sbi_mbs_session_key_match(&binding->key, &key)) {
            ogs_warn("The MBS session has a PCF [%s]", binding->id);
            send_existing(stream, binding);
            ogs_sbi_mbs_session_key_free(&key);
            cJSON_Delete(body);
            return;
        }
    }

    binding = ogs_calloc(1, sizeof(*binding));
    ogs_assert(binding);
    binding->id = ogs_msprintf("%u", ++mbs_binding_seq);
    binding->key = key;
    binding->recovery_time = recovery_time;
    binding->doc = cJSON_CreateObject();
    ogs_assert(binding->id && binding->doc);
    /* the recoveryTime is only for the request: it is not in the representation */
    for (i = 0; i < (int)OGS_ARRAY_SIZE(kept); i++)
        if (ogs_sbi_json_get(body, kept[i]))
            cJSON_AddItemToObject(binding->doc, kept[i], cJSON_Duplicate(ogs_sbi_json_get(body, kept[i]), 1));
    ogs_list_add(&mbs_binding_list, binding);

    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management);
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS;
    header.resource.component[1] = binding->id;
    location = ogs_sbi_server_uri(ogs_sbi_server_from_stream(stream), &header);
    ogs_assert(location);
    doc = representation(binding, ogs_sbi_json_get(body, "suppFeat") != NULL);
    ogs_assert(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_CREATED, OGS_SBI_CONTENT_JSON_TYPE, location, doc));
    cJSON_Delete(doc);
    cJSON_Delete(body);
    ogs_free(location);
}

/* TS 29.521 V19.7.0 clause 4.2.4.4 */
static void discover_binding(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    const char *query = ogs_sbi_header_get(request->http.params, "mbs-session-id");
    bool negotiates = ogs_sbi_header_get(request->http.params, "supp-feat") != NULL, valid;
    cJSON *id, *list;
    mbs_binding_t *binding = NULL, *found = NULL;
    ogs_sbi_mbs_session_key_t key;

    if (!query) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_QUERY_PARAM_MISSING", "No [mbs-session-id]");
        return;
    }
    id = cJSON_Parse(query);
    valid = ogs_sbi_mbs_session_key_parse(&key, id);
    cJSON_Delete(id);
    if (!valid) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_QUERY_PARAM_INCORRECT", "Invalid [mbs-session-id]");
        return;
    }

    list = cJSON_CreateArray();
    ogs_assert(list);
    ogs_list_for_each(&mbs_binding_list, binding) {
        if (!ogs_sbi_mbs_session_key_match(&binding->key, &key))
            continue;
        if (found) {
            send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MULTIPLE_BINDING_INFO_FOUND",
                    "The TMGI and the multicast address have different bindings");
            goto done;
        }
        found = binding;
        cJSON_AddItemToArray(list, representation(binding, negotiates));
    }
    ogs_assert(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_OK, OGS_SBI_CONTENT_JSON_TYPE, NULL, list));

done:
    cJSON_Delete(list);
    ogs_sbi_mbs_session_key_free(&key);
}

/* TS 29.521 V19.7.0 clause 4.2.5.4 */
static void update_binding(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, mbs_binding_t *binding, const char *content)
{
    static const char *const changed[] = { "pcfFqdn", "pcfIpEndPoints", "pcfId" };
    cJSON *body = parse_body(stream, recvmsg, content);
    int i;

    if (!body)
        return;
    if (!valid_pcf(body)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "OPTIONAL_IE_INCORRECT", "Invalid [pcfFqdn], [pcfIpEndPoints] or [pcfId]");
        cJSON_Delete(body);
        return;
    }
    for (i = 0; i < (int)OGS_ARRAY_SIZE(changed); i++)
        if (ogs_sbi_json_get(body, changed[i]))
            ogs_sbi_json_set(binding->doc, changed[i], cJSON_Duplicate(ogs_sbi_json_get(body, changed[i]), 1));
    /* the recovery timestamp was that of the PCF of the registration */
    if (ogs_sbi_json_get(body, "pcfId"))
        binding->recovery_time = 0;
    cJSON_Delete(body);
    ogs_assert(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_OK, OGS_SBI_CONTENT_JSON_TYPE, NULL, binding->doc));
}

void bsf_mbs_bindings_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    const char *id;
    mbs_binding_t *binding = NULL;

    ogs_assert(stream);
    ogs_assert(recvmsg);
    ogs_assert(request);
    id = recvmsg->h.resource.component[1];

    if (!id) {
        if (!strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_POST))
            register_binding(stream, recvmsg, request->http.content);
        else if (!strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_GET))
            discover_binding(stream, recvmsg, request);
        else
            ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, "GET, POST"));
        return;
    }
    if (strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_PATCH) && strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_DELETE)) {
        ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, "PATCH, DELETE"));
        return;
    }
    ogs_list_for_each(&mbs_binding_list, binding)
        if (!strcmp(binding->id, id))
            break;
    if (!binding) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, NULL, "No such PCF for an MBS session binding");
    } else if (!strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_PATCH)) {
        update_binding(stream, recvmsg, binding, request->http.content);
    } else {
        binding_remove(binding);
        ogs_assert(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL));
    }
}
