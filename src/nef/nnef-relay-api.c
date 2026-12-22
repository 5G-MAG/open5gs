/*
 * Copyright (C) 2026 by 5G-MAG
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

#include "nnef-relay-api.h"
#include "sbi-path.h"

static const char *const mbs_us_required[] = {
    "extServiceIds", "servType", "servClass", "servAnnModes", "servNameDescs", NULL
};

/*
 * The body types are those of TS 29.580, so the required attributes are those of its MBSUserService schema.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.26.5.1.
 */
const nef_api_t nef_api_mbs_us = {
    NEF_API_NAME_MBS_US, NEF_RESOURCE_NAME_MBS_USER_SERVICES, NEF_RES_MBS_USER_SERVICE,
    "nmbsf-mbs-us", OpenAPI_service_name_nmbsf_mbs_us, mbs_us_required, "MBS User Service"
};

static const nef_api_t *const apis[] = { &nef_api_mbs_us, NULL };

const nef_api_t *nef_api_find_by_kind(nef_res_kind_e kind)
{
    int i;

    for (i = 0; apis[i]; i++) {
        if (apis[i]->kind == kind)
            return apis[i];
    }

    return NULL;
}

const nef_api_t *nef_api_find(const char *nbi_name, const char *collection)
{
    int i;

    if (!nbi_name || !collection)
        return NULL;

    for (i = 0; apis[i]; i++) {
        if (!strcmp(apis[i]->nbi_name, nbi_name) && !strcmp(apis[i]->collection, collection))
            return apis[i];
    }

    return NULL;
}

cJSON *nef_json_merge_patch(cJSON *target, cJSON *patch)
{
    cJSON *member = NULL;

    if (!cJSON_IsObject(patch)) {
        cJSON_Delete(target);
        return cJSON_Duplicate(patch, 1);
    }
    if (!cJSON_IsObject(target)) {
        cJSON_Delete(target);
        target = cJSON_CreateObject();
        ogs_assert(target);
    }

    cJSON_ArrayForEach(member, patch) {
        if (cJSON_IsNull(member)) {
            cJSON_DeleteItemFromObjectCaseSensitive(target, member->string);
        } else {
            cJSON *old = cJSON_DetachItemFromObjectCaseSensitive(target, member->string);

            cJSON_AddItemToObject(target, member->string, nef_json_merge_patch(old, member));
        }
    }

    return target;
}

static char *nef_location(ogs_sbi_stream_t *stream, const nef_api_t *api, const char *res_id)
{
    ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
    ogs_sbi_header_t h;

    ogs_assert(server);

    memset(&h, 0, sizeof(h));
    h.service.name = (char *)api->nbi_name;
    h.api.version = (char *)OGS_SBI_API_V1;
    h.resource.component[0] = (char *)api->collection;
    h.resource.component[1] = (char *)res_id;

    return ogs_sbi_server_uri(server, &h);
}

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, int status,
        const char *title, const char *detail, const char *cause)
{
    ogs_error("%s [%d]: %s", title, status, detail ? detail : "");
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, message, title, detail, cause));
}

/* The JSON object of the body of the request, or NULL after the 400 answer to the AF */
static cJSON *parse_body(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request,
        const nef_api_t *api, bool full)
{
    cJSON *doc = NULL;
    const char *missing = NULL;

    if (!request->http.content || !request->http.content_length) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "No request body",
                api->label, "MANDATORY_IE_MISSING");
        return NULL;
    }

    doc = cJSON_Parse(request->http.content);
    if (!cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The request body is not a JSON object",
                api->label, "MANDATORY_IE_INCORRECT");
        return NULL;
    }

    if (full && (missing = nef_json_missing_member(doc, api->required)) != NULL) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Mandatory attribute missing", missing,
                "MANDATORY_IE_MISSING");
        return NULL;
    }

    return doc;
}

static void forward(const nef_api_t *api, nef_res_t *res, ogs_sbi_stream_t *stream, const char *method,
        const char *content_type, const char *body)
{
    char *producer_id = res->producer_uri ? nef_uri_last_segment(res->producer_uri) : NULL;
    nef_relay_t relay;

    memset(&relay, 0, sizeof(relay));
    relay.method = method;
    relay.service_name = api->sbi_name;
    relay.resource = api->collection;
    relay.res_id = producer_id;
    relay.content_type = content_type;
    relay.body = body;

    nef_sbi_discover_and_send(api->sbi_service, NULL, nef_relay_build_request, res, stream, &relay);

    if (producer_id)
        ogs_free(producer_id);
}

void nef_api_handle_request(const nef_api_t *api, ogs_sbi_stream_t *stream,
        ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *method = message->h.method;
    const char *id = message->h.resource.component[1];
    nef_res_t *res = NULL;
    cJSON *doc = NULL;

    ogs_assert(api);
    ogs_assert(stream);

    /*
     * The AF is checked before anything is relayed; these bodies name no AF, so only a NEF without an AF list serves them.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.5.2.
     */
    if (!nef_af_is_authorized(NULL)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not authorized", api->label, NULL);
        return;
    }

    if (!id) {
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
            doc = parse_body(stream, message, request, api, true);
            if (!doc)
                return;
            cJSON_Delete(doc);

            res = nef_res_add(api->kind, NULL, NULL);
            if (!res) {
                send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Too many resources",
                        api->label, NULL);
                return;
            }
            forward(api, res, stream, OGS_SBI_HTTP_METHOD_POST, OGS_SBI_CONTENT_JSON_TYPE, request->http.content);
        } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
            /*
             * The collection answers with the services the NEF manages, not with all those of the MBSF.
             * Basis: 3GPP TS 29.522 V19.7.0, clause 5.26.2.2.3.1.
             */
            cJSON *array = cJSON_CreateArray();
            char *text = NULL;

            ogs_assert(array);
            ogs_list_for_each(&nef_self()->res_list[api->kind], res) {
                cJSON *item = res->producer_uri && res->body ? cJSON_Parse(res->body) : NULL;

                if (item)
                    cJSON_AddItemToArray(array, item);
            }
            text = cJSON_PrintUnformatted(array);
            ogs_assert(text);
            nef_relay_send(stream, OGS_SBI_HTTP_STATUS_OK, NULL, NULL, text);
            cJSON_free(text);
            cJSON_Delete(array);
        } else {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", method, NULL);
        }
        return;
    }

    res = nef_res_find(api->kind, id);
    if (!res || !res->producer_uri) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not found", message->h.uri, NULL);
        return;
    }

    if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET) || !strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        forward(api, res, stream, method, NULL, NULL);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT) || !strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        bool put = !strcmp(method, OGS_SBI_HTTP_METHOD_PUT);

        doc = parse_body(stream, message, request, api, put);
        if (!doc)
            return;
        cJSON_Delete(doc);

        if (res->pending_body)
            ogs_free(res->pending_body);
        res->pending_body = ogs_strdup(request->http.content);
        ogs_assert(res->pending_body);
        forward(api, res, stream, method, put ? OGS_SBI_CONTENT_JSON_TYPE : OGS_SBI_CONTENT_MERGE_PATCH_TYPE,
                request->http.content);
    } else {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", method, NULL);
    }
}

void nef_api_handle_response(const nef_api_t *api, nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    const char *method = response->h.method;
    bool ok = response->status >= 200 && response->status < 300;
    const char *content = response->http.content_length ? response->http.content : NULL;
    char *location = NULL;

    ogs_assert(api);
    ogs_assert(res);
    ogs_assert(response);

    if (!stream) {
        ogs_error("The AF request of the %s has already gone", api->label);
        if (!res->producer_uri)
            nef_res_remove(res);
        return;
    }

    if (!ok) {
        /* a failed creation leaves nothing behind */
        if (!res->producer_uri)
            nef_res_remove(res);
        nef_relay_producer_error(stream, response);
        return;
    }

    if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
        const char *producer_location = ogs_sbi_header_get(response->http.headers, OGS_SBI_LOCATION);

        if (response->status != OGS_SBI_HTTP_STATUS_CREATED || !producer_location || !content) {
            ogs_error("The %s was not created as TS 29.580 says: status [%d]", api->label, response->status);
            nef_res_remove(res);
            send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the producer",
                    api->label, NULL);
            return;
        }
        res->producer_uri = ogs_strdup(producer_location);
        ogs_assert(res->producer_uri);
        nef_res_set_body(res, content);

        /*
         * The Location names a resource of the NEF with the id the NEF assigned, not the resource of the MBSF.
         * Basis: 3GPP TS 29.522 V19.7.0, clause 5.26.2.2.3.2.
         */
        location = nef_location(stream, api, res->res_id);
        ogs_assert(location);
        nef_relay_send(stream, OGS_SBI_HTTP_STATUS_CREATED, NULL, location, content);
        ogs_free(location);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
        if (content)
            nef_res_set_body(res, content);
        nef_relay_send(stream, response->status, NULL, NULL, content);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT)) {
        nef_res_set_body(res, content ? content : res->pending_body);
        nef_relay_send(stream, response->status, NULL, NULL, content);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        if (content) {
            nef_res_set_body(res, content);
        } else if (res->body && res->pending_body) {
            /* 204: the NEF applies the merge patch to the representation it keeps */
            cJSON *target = cJSON_Parse(res->body), *patch = cJSON_Parse(res->pending_body);

            if (target && patch) {
                char *text = NULL;

                target = nef_json_merge_patch(target, patch);
                text = cJSON_PrintUnformatted(target);
                ogs_assert(text);
                nef_res_set_body(res, text);
                cJSON_free(text);
            }
            cJSON_Delete(target);
            cJSON_Delete(patch);
        }
        nef_relay_send(stream, response->status, NULL, NULL, content);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        nef_res_remove(res);
        nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
        return;
    } else {
        ogs_error("Unexpected method [%s]", method);
        send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the producer", api->label, NULL);
        return;
    }

    if (res->pending_body) {
        ogs_free(res->pending_body);
        res->pending_body = NULL;
    }
}
