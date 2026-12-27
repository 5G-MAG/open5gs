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

#include "sbi-path.h"
#include "nudr-build.h"
#include "identity.h"

static bool list_has(const OpenAPI_list_t *list, const char *text)
{
    OpenAPI_lnode_t *node = NULL;

    if (!list)
        return false;
    OpenAPI_list_for_each((OpenAPI_list_t *)list, node)
        if (node->data && !strcmp(node->data, text))
            return true;
    return false;
}

static void free_strings(OpenAPI_list_t *list)
{
    OpenAPI_lnode_t *node = NULL;

    if (!list)
        return;
    OpenAPI_list_for_each(list, node)
        ogs_free(node->data);
    OpenAPI_list_free(list);
}

static void failed(udm_identity_answer_t *answer, int status, const char *title, const char *cause)
{
    answer->status = status;
    answer->title = title;
    answer->cause = cause;
}

static bool is_supi(const char *ue_id)
{
    return !strncmp(ue_id, "imsi-", 5) || !strncmp(ue_id, "nai-", 4);
}

/* a GPSI of the requested type; any type when none is requested */
static bool gpsi_type_ok(const char *gpsi, const char *requested)
{
    if (!requested)
        return true;
    if (!strcmp(requested, OpenAPI_gpsi_type_ToString(OpenAPI_gpsi_type_MSISDN)))
        return !strncmp(gpsi, "msisdn-", 7);
    return !strncmp(gpsi, "extid-", 6);
}

bool udm_identity_is_request(const ogs_sbi_message_t *message)
{
    if (!message->h.service.name ||
            strcmp(message->h.service.name, OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_sdm)) != 0 ||
            strcmp(message->h.method, OGS_SBI_HTTP_METHOD_GET) != 0 || !message->h.resource.component[0] ||
            !message->h.resource.component[1] || message->h.resource.component[2])
        return false;
    return !strcmp(message->h.resource.component[1], OGS_SBI_RESOURCE_NAME_ID_TRANSLATION_RESULT) ||
        (!strcmp(message->h.resource.component[0], OGS_SBI_RESOURCE_NAME_GROUP_DATA) &&
         !strcmp(message->h.resource.component[1], OGS_SBI_RESOURCE_NAME_GROUP_IDENTIFIERS));
}

void udm_identity_translate(const char *ue_id, const char *af_id, const char *requested_gpsi_type,
        const OpenAPI_identity_data_t *data, udm_identity_answer_t *answer)
{
    OpenAPI_lnode_t *node = NULL;
    OpenAPI_list_t *more = NULL;
    char *supi = NULL, *gpsi = NULL;
    bool by_supi = is_supi(ue_id);

    memset(answer, 0, sizeof(*answer));
    /* the AF that is not allowed to get the identities of the UE; no allowedAfIds lets any AF */
    if (af_id && data->allowed_af_ids && !list_has(data->allowed_af_ids, af_id)) {
        failed(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not allowed", "AF_NOT_ALLOWED");
        return;
    }
    more = OpenAPI_list_create();
    ogs_assert(more);

    if (by_supi) {
        supi = ogs_strdup(ue_id);
        ogs_assert(supi);
        /* the GPSI that is specific to the AF, else the GPSIs of the UE; the MSISDN is the first of them */
        if (af_id && data->af_id_gpsis)
            OpenAPI_list_for_each(data->af_id_gpsis, node) {
                OpenAPI_map_t *map = node->data;

                if (map && map->key && map->value && !strcmp(map->key, af_id) && !gpsi &&
                        gpsi_type_ok(map->value, requested_gpsi_type))
                    gpsi = ogs_strdup(map->value);
            }
        if (data->gpsi_list)
            OpenAPI_list_for_each(data->gpsi_list, node) {
                const char *text = node->data;

                if (!text || !gpsi_type_ok(text, requested_gpsi_type))
                    continue;
                if (!gpsi)
                    gpsi = ogs_strdup(text);
                else if (strcmp(gpsi, text) != 0 && !list_has(more, text))
                    OpenAPI_list_add(more, ogs_strdup(text));
            }
        if (!gpsi) {
            ogs_free(supi);
            free_strings(more);
            failed(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "No GPSI", "DATA_NOT_FOUND");
            return;
        }
    } else {
        if (data->supi_list)
            OpenAPI_list_for_each(data->supi_list, node) {
                const char *text = node->data;

                if (!text)
                    continue;
                if (!supi)
                    supi = ogs_strdup(text);
                else if (strcmp(supi, text) != 0 && !list_has(more, text))
                    OpenAPI_list_add(more, ogs_strdup(text));
            }
        if (!supi) {
            free_strings(more);
            failed(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "No SUPI", "DATA_NOT_FOUND");
            return;
        }
    }
    if (!more->count) {
        OpenAPI_list_free(more);
        more = NULL;
    }
    answer->result = OpenAPI_id_translation_result_create(NULL, supi, gpsi, by_supi ? NULL : more, by_supi ? more : NULL);
    ogs_assert(answer->result);
    answer->status = OGS_SBI_HTTP_STATUS_OK;
}

void udm_group_identifiers_answer(const char *af_id, OpenAPI_group_identifiers_t *group, udm_identity_answer_t *answer)
{
    memset(answer, 0, sizeof(*answer));
    if (af_id && group->allowed_af_ids && !list_has(group->allowed_af_ids, af_id)) {
        OpenAPI_group_identifiers_free(group);
        failed(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not allowed", "AF_NOT_ALLOWED");
        return;
    }
    /* the AF identifiers are the authorization data of the UDR, not part of the answer */
    free_strings(group->allowed_af_ids);
    group->allowed_af_ids = NULL;
    answer->group = group;
    answer->status = OGS_SBI_HTTP_STATUS_OK;
}

void udm_identity_answer_clear(udm_identity_answer_t *answer)
{
    if (answer->result)
        OpenAPI_id_translation_result_free(answer->result);
    if (answer->group)
        OpenAPI_group_identifiers_free(answer->group);
    memset(answer, 0, sizeof(*answer));
}

/* ---------------------------------------------------------------- the request */

static char *copy_of(const char *text)
{
    return text ? ogs_strdup(text) : NULL;
}

udm_identity_t *udm_identity_new(const ogs_sbi_message_t *message, int *status, const char **title, const char **cause)
{
    udm_identity_t *identity = NULL;
    const char *type = message->param.requested_gpsi_type;
    bool group = !strcmp(message->h.resource.component[0], OGS_SBI_RESOURCE_NAME_GROUP_DATA);

    /* Either ext-group-id or int-group-id shall be present in the request. */
    if (group && !message->param.ext_group_id && !message->param.int_group_id) {
        *status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        *title = "No group identifier";
        *cause = "MANDATORY_QUERY_PARAM_MISSING";
        return NULL;
    }
    if (type && strcmp(type, OpenAPI_gpsi_type_ToString(OpenAPI_gpsi_type_MSISDN)) != 0 &&
            strcmp(type, OpenAPI_gpsi_type_ToString(OpenAPI_gpsi_type_EXT_ID)) != 0) {
        *status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        *title = "Invalid requested-gpsi-type";
        *cause = "INVALID_QUERY_PARAM";
        return NULL;
    }

    identity = ogs_calloc(1, sizeof(*identity));
    ogs_assert(identity);
    identity->group = group;
    identity->ue_id = group ? NULL : copy_of(message->h.resource.component[0]);
    identity->af_id = copy_of(message->param.af_id);
    identity->requested_gpsi_type = copy_of(type);
    identity->ext_group_id = copy_of(message->param.ext_group_id);
    identity->int_group_id = copy_of(message->param.int_group_id);
    identity->ue_id_ind = message->param.ue_id_ind && !strcmp(message->param.ue_id_ind, "true");

    return identity;
}

void udm_identity_free(udm_identity_t *identity)
{
    if (identity->ue_id)
        ogs_free(identity->ue_id);
    if (identity->af_id)
        ogs_free(identity->af_id);
    if (identity->requested_gpsi_type)
        ogs_free(identity->requested_gpsi_type);
    if (identity->ext_group_id)
        ogs_free(identity->ext_group_id);
    if (identity->int_group_id)
        ogs_free(identity->int_group_id);
    ogs_free(identity);
}

udm_ue_t *udm_identity_add_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    udm_identity_t *identity = NULL;
    udm_ue_t *udm_ue = NULL;
    int status = 0;
    const char *title = NULL, *cause = NULL;

    identity = udm_identity_new(message, &status, &title, &cause);
    if (!identity) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, status, message, title, message->h.uri, cause));
        return NULL;
    }
    udm_ue = udm_ue_add_identity(identity);
    if (!udm_ue) {
        udm_identity_free(identity);
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, message, "No context",
                message->h.uri, NULL));
    }
    return udm_ue;
}

bool udm_nudm_sdm_handle_identity(udm_ue_t *udm_ue, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    udm_identity_t *identity = udm_ue->identity;
    int r;

    ogs_assert(identity);
    (void)recvmsg;
    r = udm_ue_sbi_discover_and_send(OpenAPI_service_name_nudr_dr, NULL,
            identity->group ? udm_nudr_dr_build_query_group_identifiers : udm_nudr_dr_build_query_identity_data,
            udm_ue, stream, UDM_SBI_NO_STATE, NULL);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);
    return r == OGS_OK;
}

/* ---------------------------------------------------------------- the query to the UDR */

ogs_sbi_request_t *udm_nudr_dr_build_query_identity_data(udm_ue_t *udm_ue, void *data)
{
    ogs_sbi_message_t sendmsg;

    (void)data;
    ogs_assert(udm_ue && udm_ue->identity && udm_ue->identity->ue_id);
    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    sendmsg.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    sendmsg.h.api.version = (char *)OGS_SBI_API_V1;
    sendmsg.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTION_DATA;
    sendmsg.h.resource.component[1] = udm_ue->identity->ue_id;
    sendmsg.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_IDENTITY_DATA;

    return ogs_sbi_build_request(&sendmsg);
}

ogs_sbi_request_t *udm_nudr_dr_build_query_group_identifiers(udm_ue_t *udm_ue, void *data)
{
    ogs_sbi_message_t sendmsg;

    (void)data;
    ogs_assert(udm_ue && udm_ue->identity);
    memset(&sendmsg, 0, sizeof(sendmsg));
    sendmsg.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    sendmsg.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    sendmsg.h.api.version = (char *)OGS_SBI_API_V1;
    sendmsg.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTION_DATA;
    sendmsg.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_GROUP_DATA;
    sendmsg.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_GROUP_IDENTIFIERS;
    sendmsg.param.ext_group_id = udm_ue->identity->ext_group_id;
    sendmsg.param.int_group_id = udm_ue->identity->int_group_id;
    if (udm_ue->identity->ue_id_ind)
        sendmsg.param.ue_id_ind = (char *)"true";

    return ogs_sbi_build_request(&sendmsg);
}

/* ---------------------------------------------------------------- the answer of the UDR */

static bool send_answer(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, udm_identity_answer_t *answer)
{
    ogs_sbi_message_t sendmsg;
    ogs_sbi_response_t *response = NULL;
    bool ok = answer->status == OGS_SBI_HTTP_STATUS_OK;

    if (ok) {
        memset(&sendmsg, 0, sizeof(sendmsg));
        sendmsg.IdTranslationResult = answer->result;
        sendmsg.GroupIdentifiers = answer->group;
        response = ogs_sbi_build_response(&sendmsg, answer->status);
        ogs_assert(response);
        ogs_assert(true == ogs_sbi_server_send_response(stream, response));
    } else {
        ogs_assert(true ==
            ogs_sbi_server_send_error(stream, answer->status, recvmsg, answer->title, NULL, answer->cause));
    }
    udm_identity_answer_clear(answer);
    return ok;
}

/* The error of the UDR is the error of the UDM: a 4xx with its cause, else a failure of the UDM */
static void udr_failed(ogs_sbi_message_t *recvmsg, udm_identity_answer_t *answer)
{
    int status = recvmsg->res_status;

    memset(answer, 0, sizeof(*answer));
    if (status >= 400 && status < 500)
        failed(answer, status, "The UDR has no data", recvmsg->ProblemDetails ? recvmsg->ProblemDetails->cause : NULL);
    else
        failed(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "No data from the UDR", NULL);
}

void udm_identity_answer_from_udr(const udm_identity_t *identity, ogs_sbi_message_t *recvmsg, udm_identity_answer_t *answer)
{
    if (!identity->group && recvmsg->res_status == OGS_SBI_HTTP_STATUS_OK && recvmsg->IdentityData) {
        udm_identity_translate(identity->ue_id, identity->af_id, identity->requested_gpsi_type, recvmsg->IdentityData, answer);
    } else if (identity->group && recvmsg->res_status == OGS_SBI_HTTP_STATUS_OK && recvmsg->GroupIdentifiers) {
        /* the UDM answers with the data that it takes from the message */
        udm_group_identifiers_answer(identity->af_id, recvmsg->GroupIdentifiers, answer);
        recvmsg->GroupIdentifiers = NULL;
    } else {
        udr_failed(recvmsg, answer);
    }
}

bool udm_nudr_dr_handle_identity_data(udm_ue_t *udm_ue, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    udm_identity_answer_t answer;

    ogs_assert(udm_ue->identity && !udm_ue->identity->group);
    udm_identity_answer_from_udr(udm_ue->identity, recvmsg, &answer);
    return send_answer(stream, recvmsg, &answer);
}

bool udm_nudr_dr_handle_group_identifiers(udm_ue_t *udm_ue, ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    udm_identity_answer_t answer;

    ogs_assert(udm_ue->identity && udm_ue->identity->group);
    udm_identity_answer_from_udr(udm_ue->identity, recvmsg, &answer);
    return send_answer(stream, recvmsg, &answer);
}
