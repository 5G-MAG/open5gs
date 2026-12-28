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
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <arpa/inet.h>
#include <ctype.h>

#include "nnef-iptv.h"
#include "nnef-relay-api.h"
#include "nnef-request.h"
#include "sbi-path.h"

#define UDR_SERVICE "nudr-dr"
#define UDM_SERVICE "nudm-sdm"
#define IPTV_CONFIG_DATA "iptvConfigData"
#define EXT_GROUP_ID_PREFIX "extgroupid-"

/* The operations of the AF, and the step of the operation that waits for an answer: the UDM maps the identity, the UDR stores it */
enum { OP_CREATE = 1, OP_REPLACE, OP_MODIFY, OP_DELETE };
enum { STEP_TRANSLATE = 1, STEP_UDR };
#define PHASE(step, op) (((step) << 4) | (op))
#define STEP_OF(phase) ((phase) >> 4)
#define OP_OF(phase) ((phase) & 0xf)

static char detail_buffer[160];

static int bad_request(const char *name, const char **detail, const char **cause, const char *why)
{
    snprintf(detail_buffer, sizeof(detail_buffer), "%s", name);
    *detail = detail_buffer;
    *cause = why;

    return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
}

static cJSON *member(const cJSON *doc, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(doc, name);
}

static const char *string_of(const cJSON *doc, const char *name)
{
    cJSON *item = member(doc, name);

    return cJSON_IsString(item) ? item->valuestring : NULL;
}

/* A copy of the text of \p doc for ogs_free() */
static char *print_json(const cJSON *doc)
{
    char *text = cJSON_PrintUnformatted(doc), *copy = NULL;

    ogs_assert(text);
    copy = ogs_strdup(text);
    ogs_assert(copy);
    cJSON_free(text);

    return copy;
}

static bool is_ipv4(const cJSON *item)
{
    struct in_addr a;

    return cJSON_IsString(item) && inet_pton(AF_INET, item->valuestring, &a) == 1;
}

static bool is_ipv6(const cJSON *item)
{
    struct in6_addr a;

    return cJSON_IsString(item) && inet_pton(AF_INET6, item->valuestring, &a) == 1;
}

static bool ext_group_id_is_valid(const char *id)
{
    const size_t prefix = strlen(EXT_GROUP_ID_PREFIX);
    const char *at = NULL;

    if (!id || strncmp(id, EXT_GROUP_ID_PREFIX, prefix))
        return false;
    at = strchr(id + prefix, '@');

    return at && at > id + prefix && at[1] && !strchr(at + 1, '@');
}

static bool snssai_is_valid(const cJSON *snssai)
{
    cJSON *sst = member(snssai, "sst"), *sd = member(snssai, "sd");
    size_t i;

    if (!cJSON_IsObject(snssai) || !cJSON_IsNumber(sst) || sst->valuedouble < 0 || sst->valuedouble > 255)
        return false;
    if (!sd)
        return true;
    if (!cJSON_IsString(sd) || strlen(sd->valuestring) != 6)
        return false;
    for (i = 0; i < 6; i++) {
        if (!isxdigit((unsigned char)sd->valuestring[i]))
            return false;
    }

    return true;
}

/*
 * A MulticastAccessControl: the access right status is mandatory and one of the three the enumeration has, the addresses are IPv4
 * or IPv6 addresses as their name says, and at least one of the addresses of the multicast channel is given.
 * Basis: 3GPP TS 29.522 V19.7.0, clauses 5.9.2.3.3 and 5.9.2.4.3.
 */
static int check_access(const char *key, cJSON *entry, const char **detail, const char **cause)
{
    static const char *const status[] = { "FULLY_ALLOWED", "PREVIEW_ALLOWED", "NO_ALLOWED", NULL };
    cJSON *acc = member(entry, "accStatus"), *v4 = member(entry, "multicastV4Addr"), *v6 = member(entry, "multicastV6Addr");
    cJSON *s4 = member(entry, "srcIpv4Addr"), *s6 = member(entry, "srcIpv6Addr");
    char name[128];
    int i;

    if (!cJSON_IsObject(entry)) {
        snprintf(name, sizeof(name), "multiAccCtrls.%s", key);
        return bad_request(name, detail, cause, "MANDATORY_IE_INCORRECT");
    }
    if (!acc) {
        snprintf(name, sizeof(name), "multiAccCtrls.%s.accStatus", key);
        return bad_request(name, detail, cause, "MANDATORY_IE_MISSING");
    }
    for (i = 0; cJSON_IsString(acc) && status[i]; i++) {
        if (!strcmp(acc->valuestring, status[i]))
            break;
    }
    if (!cJSON_IsString(acc) || !status[i]) {
        snprintf(name, sizeof(name), "multiAccCtrls.%s.accStatus", key);
        return bad_request(name, detail, cause, "MANDATORY_IE_INCORRECT");
    }
    if (!v4 && !v6) {
        snprintf(name, sizeof(name), "multiAccCtrls.%s.multicastV4Addr", key);
        return bad_request(name, detail, cause, "MANDATORY_IE_MISSING");
    }
    if ((v4 && !is_ipv4(v4)) || (v6 && !is_ipv6(v6)) || (s4 && !is_ipv4(s4)) || (s6 && !is_ipv6(s6))) {
        const char *bad = (v4 && !is_ipv4(v4)) ? "multicastV4Addr" : (v6 && !is_ipv6(v6)) ? "multicastV6Addr" :
            (s4 && !is_ipv4(s4)) ? "srcIpv4Addr" : "srcIpv6Addr";

        snprintf(name, sizeof(name), "multiAccCtrls.%s.%s", key, bad);
        return bad_request(name, detail, cause, "MANDATORY_IE_INCORRECT");
    }

    return 0;
}

int nef_iptv_check_data(cJSON *doc, const char **detail, const char **cause)
{
    cJSON *maps = NULL, *entry = NULL, *gpsi = NULL, *group = NULL, *item = NULL;
    int status;

    ogs_assert(detail);
    ogs_assert(cause);
    *detail = NULL;
    *cause = NULL;

    if (!cJSON_IsObject(doc))
        return bad_request("IptvConfigData", detail, cause, "MANDATORY_IE_INCORRECT");

    /* afAppId, multiAccCtrls and suppFeat are mandatory.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 5.9.2.3.2. */
    if (!member(doc, "afAppId"))
        return bad_request("afAppId", detail, cause, "MANDATORY_IE_MISSING");
    if (!string_of(doc, "afAppId") || !*string_of(doc, "afAppId"))
        return bad_request("afAppId", detail, cause, "MANDATORY_IE_INCORRECT");
    maps = member(doc, "multiAccCtrls");
    if (!maps)
        return bad_request("multiAccCtrls", detail, cause, "MANDATORY_IE_MISSING");
    /* the map has one or more entries (cardinality 1..N); any string is a key */
    if (!cJSON_IsObject(maps) || !maps->child)
        return bad_request("multiAccCtrls", detail, cause, "MANDATORY_IE_INCORRECT");
    if (!member(doc, "suppFeat"))
        return bad_request("suppFeat", detail, cause, "MANDATORY_IE_MISSING");
    if (!string_of(doc, "suppFeat"))
        return bad_request("suppFeat", detail, cause, "MANDATORY_IE_INCORRECT");

    /* Only one of the "gpsi" or "exterGroupId" attribute shall be provided.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 5.9.2.3.2. */
    gpsi = member(doc, "gpsi");
    group = member(doc, "exterGroupId");
    if (!gpsi && !group)
        return bad_request("gpsi", detail, cause, "MANDATORY_IE_MISSING");
    if (gpsi && group)
        return bad_request("exterGroupId", detail, cause, "MANDATORY_IE_INCORRECT");
    if (gpsi && (!string_of(doc, "gpsi") || !*string_of(doc, "gpsi")))
        return bad_request("gpsi", detail, cause, "MANDATORY_IE_INCORRECT");
    if (group && !ext_group_id_is_valid(string_of(doc, "exterGroupId")))
        return bad_request("exterGroupId", detail, cause, "MANDATORY_IE_INCORRECT");

    item = member(doc, "dnn");
    if (item && (!cJSON_IsString(item) || !*item->valuestring))
        return bad_request("dnn", detail, cause, "MANDATORY_IE_INCORRECT");
    item = member(doc, "snssai");
    if (item && !snssai_is_valid(item))
        return bad_request("snssai", detail, cause, "MANDATORY_IE_INCORRECT");
    item = member(doc, "mtcProviderId");
    if (item && !cJSON_IsString(item))
        return bad_request("mtcProviderId", detail, cause, "MANDATORY_IE_INCORRECT");

    cJSON_ArrayForEach(entry, maps) {
        status = check_access(entry->string, entry, detail, cause);
        if (status)
            return status;
    }

    return 0;
}

int nef_iptv_check_patch(cJSON *patch, const char **detail, const char **cause)
{
    cJSON *maps = NULL, *entry = NULL;

    ogs_assert(detail);
    ogs_assert(cause);
    *detail = NULL;
    *cause = NULL;

    if (!cJSON_IsObject(patch))
        return bad_request("IptvConfigDataPatch", detail, cause, "MANDATORY_IE_INCORRECT");
    maps = member(patch, "multiAccCtrls");
    if (!maps)
        return 0;
    /* a JSON Merge Patch takes an entry away with null; the map the patch gives has one entry at least (cardinality 1..N)
     * Basis: 3GPP TS 29.522 V19.7.0, clause 5.9.2.3.4. */
    if (!cJSON_IsObject(maps) || !maps->child)
        return bad_request("multiAccCtrls", detail, cause, "MANDATORY_IE_INCORRECT");
    cJSON_ArrayForEach(entry, maps) {
        int status;

        if (cJSON_IsNull(entry))
            continue;
        status = check_access(entry->string, entry, detail, cause);
        if (status)
            return status;
    }

    return 0;
}

char *nef_iptv_stored(cJSON *doc)
{
    cJSON *copy = cJSON_Duplicate(doc, 1);
    char *text = NULL;

    ogs_assert(copy);
    cJSON_DeleteItemFromObjectCaseSensitive(copy, "self");
    /* the API has no feature (table 5.9.3-1), so the features both sides support are none */
    cJSON_DeleteItemFromObjectCaseSensitive(copy, "suppFeat");
    cJSON_AddStringToObject(copy, "suppFeat", "0");
    text = print_json(copy);
    cJSON_Delete(copy);

    return text;
}

char *nef_iptv_apply_patch(const char *stored_text, cJSON *patch)
{
    cJSON *doc = stored_text ? cJSON_Parse(stored_text) : NULL, *item = NULL, *old = NULL;
    char *text = NULL;

    if (!cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        return NULL;
    }
    /* only the attribute of IptvConfigDataPatch is the patch's; RFC 7386 merges what it holds */
    item = member(patch, "multiAccCtrls");
    if (item) {
        old = cJSON_DetachItemFromObjectCaseSensitive(doc, "multiAccCtrls");
        cJSON_AddItemToObject(doc, "multiAccCtrls", nef_json_merge_patch(old, item));
    }
    text = print_json(doc);
    cJSON_Delete(doc);

    return text;
}

char *nef_iptv_af_data(const char *stored_text, const char *self_uri)
{
    cJSON *doc = stored_text ? cJSON_Parse(stored_text) : NULL;
    char *text = NULL;

    if (!cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        return NULL;
    }
    if (self_uri) {
        cJSON *link = cJSON_AddObjectToObject(doc, "self");

        ogs_assert(link);
        cJSON_AddStringToObject(link, "href", self_uri);
    }
    text = print_json(doc);
    cJSON_Delete(doc);

    return text;
}

char *nef_iptv_identity(const char *stored_text, bool *group)
{
    cJSON *doc = stored_text ? cJSON_Parse(stored_text) : NULL;
    const char *id = NULL;
    char *copy = NULL;

    ogs_assert(group);
    *group = false;
    if (!cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        return NULL;
    }
    id = string_of(doc, "gpsi");
    if (!id) {
        id = string_of(doc, "exterGroupId");
        *group = id != NULL;
    }
    if (id)
        copy = ogs_strdup(id);
    cJSON_Delete(doc);

    return copy;
}

/* The {"name": value} of the string \p from of \p body, as JSON text, or NULL */
static char *ids_of(const char *body, const char *from, const char *name)
{
    cJSON *doc = body ? cJSON_Parse(body) : NULL, *ids = NULL;
    const char *value = string_of(doc, from);
    char *text = NULL;

    if (value && *value) {
        ids = cJSON_CreateObject();
        ogs_assert(ids);
        cJSON_AddStringToObject(ids, name, value);
        text = print_json(ids);
        cJSON_Delete(ids);
    }
    cJSON_Delete(doc);

    return text;
}

char *nef_iptv_ids_of_ue(const char *body)
{
    return ids_of(body, "supi", "supi");
}

char *nef_iptv_ids_of_group(const char *body)
{
    return ids_of(body, "intGroupId", "interGroupId");
}

char *nef_iptv_udr_data(const char *stored_text, const char *ids_text)
{
    static const char *const names[] = { "dnn", "snssai", "afAppId", "multiAccCtrls", NULL };
    cJSON *doc = stored_text ? cJSON_Parse(stored_text) : NULL, *ids = ids_text ? cJSON_Parse(ids_text) : NULL;
    cJSON *out = NULL, *item = NULL;
    char *text = NULL;
    int i;

    if (!cJSON_IsObject(doc) || !cJSON_IsObject(ids)) {
        cJSON_Delete(doc);
        cJSON_Delete(ids);
        return NULL;
    }
    out = cJSON_CreateObject();
    ogs_assert(out);
    if (string_of(ids, "supi"))
        cJSON_AddStringToObject(out, "supi", string_of(ids, "supi"));
    if (string_of(ids, "interGroupId"))
        cJSON_AddStringToObject(out, "interGroupId", string_of(ids, "interGroupId"));
    for (i = 0; names[i]; i++) {
        item = member(doc, names[i]);
        if (item)
            cJSON_AddItemToObject(out, names[i], cJSON_Duplicate(item, 1));
    }
    text = print_json(out);
    cJSON_Delete(out);
    cJSON_Delete(doc);
    cJSON_Delete(ids);

    return text;
}

char *nef_iptv_udr_patch(cJSON *patch)
{
    cJSON *out = cJSON_CreateObject(), *item = member(patch, "multiAccCtrls");
    char *text = NULL;

    ogs_assert(out);
    if (item)
        cJSON_AddItemToObject(out, "multiAccCtrls", cJSON_Duplicate(item, 1));
    text = print_json(out);
    cJSON_Delete(out);

    return text;
}

/* ---------------------------------------------------------------- the resources */

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, int status, const char *title,
        const char *detail, const char *cause)
{
    ogs_error("%s [%d]: %s", title, status, detail ? detail : "");
    ogs_assert(true == nef_relay_send_error(stream, status, message, title, detail, cause));
}

/* {apiRoot}/3gpp-iptvconfiguration/v1/{afId}/configurations[/{configurationId}] */
static char *resource_uri(ogs_sbi_stream_t *stream, const char *af_id, const char *res_id)
{
    ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
    ogs_sbi_header_t h;

    ogs_assert(server);
    memset(&h, 0, sizeof(h));
    h.service.name = (char *)NEF_API_NAME_IPTV;
    h.api.version = (char *)OGS_SBI_API_V1;
    h.resource.component[0] = (char *)af_id;
    h.resource.component[1] = (char *)NEF_RESOURCE_NAME_IPTV_CONFIGURATIONS;
    h.resource.component[2] = (char *)res_id;

    return ogs_sbi_server_uri(server, &h);
}

ogs_sbi_request_t *nef_iptv_build_udm_request(nef_res_t *res, void *data)
{
    cJSON *doc = cJSON_Parse(res->pending_body);
    const char *gpsi = string_of(doc, "gpsi"), *group = string_of(doc, "exterGroupId");
    nef_relay_t relay;
    ogs_sbi_request_t *request = NULL;

    (void)data;
    memset(&relay, 0, sizeof(relay));
    relay.method = OGS_SBI_HTTP_METHOD_GET;
    relay.service_name = UDM_SERVICE;
    relay.api_version = OGS_SBI_API_V2;
    /* the AF, which the UDM checks against the AFs that are allowed to get the identifiers of the UE or the group (the "af-id" of
     * tables 6.1.3.12.3.1-1 and 6.1.3.20.3.1-1 of TS 29.503 V19.7.0); without it no authorization on the AF is made */
    relay.query_name2 = "af-id";
    relay.query_value2 = res->af_id;
    if (gpsi) {
        /* the identifier translation: the SUPI of the GPSI (TS 29.503 clause 5.2.2.2.10) */
        relay.resource = gpsi;
        relay.res_id = "id-translation-result";
    } else {
        /* the identifiers of the group (TS 29.503 clause 6.1.3.20) */
        relay.resource = "group-data";
        relay.res_id = "group-identifiers";
        relay.query_name = "ext-group-id";
        relay.query_value = group;
    }
    request = nef_relay_build_request(res, &relay);
    cJSON_Delete(doc);

    return request;
}

ogs_sbi_request_t *nef_iptv_build_udr_request(nef_res_t *res, void *data)
{
    nef_relay_t relay;
    char *body = NULL;
    ogs_sbi_request_t *request = NULL;

    (void)data;
    memset(&relay, 0, sizeof(relay));
    relay.service_name = UDR_SERVICE;
    relay.resource = OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
    relay.res_id = IPTV_CONFIG_DATA;
    relay.res_id2 = res->res_id;
    switch (OP_OF(res->phase)) {
    case OP_MODIFY:
        relay.method = OGS_SBI_HTTP_METHOD_PATCH;
        relay.content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
        relay.body = res->iptv_patch;
        break;
    case OP_DELETE:
        relay.method = OGS_SBI_HTTP_METHOD_DELETE;
        break;
    default:
        relay.method = OGS_SBI_HTTP_METHOD_PUT;
        body = nef_iptv_udr_data(res->pending_body, res->iptv_ids);
        relay.body = body;
        break;
    }
    request = nef_relay_build_request(res, &relay);
    if (body)
        ogs_free(body);

    return request;
}

static bool busy(const nef_res_t *res)
{
    return res->phase != 0;
}

/* The operation ends: what it left is dropped; a resource that was being created goes with it */
static void end_operation(nef_res_t *res)
{
    if (res->pending_body) {
        ogs_free(res->pending_body);
        res->pending_body = NULL;
    }
    if (res->iptv_patch) {
        ogs_free(res->iptv_patch);
        res->iptv_patch = NULL;
    }
    if (res->iptv_ids) {
        ogs_free(res->iptv_ids);
        res->iptv_ids = NULL;
    }
    res->phase = 0;
    if (!res->body)
        nef_res_remove(res);
}

static void send_data(ogs_sbi_stream_t *stream, nef_res_t *res, int status, const char *location)
{
    char *text = nef_iptv_af_data(res->body, NULL);

    ogs_assert(text);
    nef_relay_send(stream, status, NULL, location, text);
    ogs_free(text);
}

/* The UDR has the configuration as the operation made it: the AF is answered, and the NEF keeps what the operation led to */
static void finish(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    int op = OP_OF(res->phase);
    char *location = NULL;

    if (op == OP_DELETE) {
        if (stream)
            nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
        nef_res_remove(res);
        return;
    }

    nef_res_set_body(res, res->pending_body);
    end_operation(res);
    if (!stream)
        return;
    if (op == OP_CREATE) {
        location = resource_uri(stream, res->af_id, res->res_id);
        ogs_assert(location);
        send_data(stream, res, OGS_SBI_HTTP_STATUS_CREATED, location);
        ogs_free(location);
    } else {
        send_data(stream, res, OGS_SBI_HTTP_STATUS_OK, NULL);
    }
}

static void start_udr(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    res->phase = PHASE(STEP_UDR, OP_OF(res->phase));
    if (nef_sbi_discover_and_send(OpenAPI_service_name_nudr_dr, NULL, nef_iptv_build_udr_request, res, stream, NULL) != OGS_OK)
        end_operation(res);
}

static void start_translation(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    res->phase = PHASE(STEP_TRANSLATE, OP_OF(res->phase));
    if (nef_sbi_discover_and_send(OpenAPI_service_name_nudm_sdm, NULL, nef_iptv_build_udm_request, res, stream, NULL) != OGS_OK)
        end_operation(res);
}

/* A producer refused or failed: its answer is the AF's, with its cause; what the NEF has stored stays as it was */
static void fail(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response, const char *producer)
{
    if (stream && response)
        nef_relay_producer_error(stream, response);
    else if (stream)
        send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer", producer, NULL);
    ogs_warn("The IPTV configuration stopped at the %s [%d]", producer, response ? response->status : 0);
    end_operation(res);
}

void nef_iptv_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    int status = response ? response->status : 0;
    char *ids = NULL;

    if (!res->phase) {
        ogs_error("The answer is for an IPTV configuration request that has gone");
        return;
    }

    if (STEP_OF(res->phase) == STEP_TRANSLATE) {
        if (status != OGS_SBI_HTTP_STATUS_OK) {
            fail(res, stream, response, "UDM");
            return;
        }
        if (res->iptv_ids) {
            ogs_free(res->iptv_ids);
            res->iptv_ids = NULL;
        }
        {
            bool group = false;
            char *identity = nef_iptv_identity(res->pending_body, &group);

            ids = group ? nef_iptv_ids_of_group(response->http.content) : nef_iptv_ids_of_ue(response->http.content);
            if (identity)
                ogs_free(identity);
        }
        /* an answer that has no identifier is not the answer of the UDM */
        if (!ids) {
            fail(res, stream, NULL, "UDM");
            return;
        }
        res->iptv_ids = ids;
        start_udr(res, stream);
        return;
    }

    if (status < 200 || status > 299) {
        fail(res, stream, response, "UDR");
        return;
    }
    finish(res, stream);
}

void nef_iptv_request_timeout(nef_res_t *res)
{
    if (res->kind == NEF_RES_IPTV_CONFIG)
        end_operation(res);
}

/* The body of the AF as JSON, the check of its content, and the data the NEF keeps when it is served */
static int read_data(ogs_sbi_request_t *request, cJSON **doc, const char **detail, const char **cause)
{
    *doc = request->http.content ? cJSON_Parse(request->http.content) : NULL;

    return nef_iptv_check_data(*doc, detail, cause);
}

static void data_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, int status, const char *detail, const char *cause)
{
    send_error(stream, message, status, cause && !strcmp(cause, "MANDATORY_IE_MISSING") ? "Mandatory attribute missing" :
            "Invalid request body", detail, cause);
}

/*
 * The AF creates the configuration or replaces it: the data is checked, the UDM maps the GPSI or the group, and the UDR stores it.
 * Basis: 3GPP TS 29.522 V19.7.0, clauses 5.9.1.2.3.3 and 5.9.1.3.3.3; 3GPP TS 23.316 V19.2.0, clause 7.7.1.1.4.
 */
static void handle_write(nef_res_t *res, int op, const char *af_id, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message,
        ogs_sbi_request_t *request)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = NULL;
    int status = read_data(request, &doc, &detail, &cause);

    if (status) {
        cJSON_Delete(doc);
        data_error(stream, message, status, detail, cause);
        return;
    }
    if (!res) {
        res = nef_res_add(NEF_RES_IPTV_CONFIG, NULL, NULL);
        if (!res) {
            cJSON_Delete(doc);
            send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Too many resources", NULL, NULL);
            return;
        }
        res->af_id = ogs_strdup(af_id);
        ogs_assert(res->af_id);
    }
    res->pending_body = nef_iptv_stored(doc);
    cJSON_Delete(doc);
    res->phase = PHASE(0, op);
    start_translation(res, stream);
}

/* The AF modifies the access control entries: the data it leads to is checked as a whole, and the UDR modifies its configuration */
static void handle_modify(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *patch = request->http.content ? cJSON_Parse(request->http.content) : NULL, *merged = NULL;
    char *merged_text = NULL;
    int status = nef_iptv_check_patch(patch, &detail, &cause);

    if (!status) {
        merged_text = nef_iptv_apply_patch(res->body, patch);
        merged = merged_text ? cJSON_Parse(merged_text) : NULL;
        status = merged ? nef_iptv_check_data(merged, &detail, &cause) : OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
    }
    if (status) {
        cJSON_Delete(patch);
        cJSON_Delete(merged);
        if (merged_text)
            ogs_free(merged_text);
        data_error(stream, message, status, detail, cause);
        return;
    }
    res->pending_body = merged_text;
    res->iptv_patch = nef_iptv_udr_patch(patch);
    res->phase = PHASE(0, OP_MODIFY);
    cJSON_Delete(merged);
    cJSON_Delete(patch);
    start_udr(res, stream);
}

/*
 * The configurations of the AF that the NEF holds; one that is being created, with nothing stored yet, is not there.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.9.1.2.3.2.
 */
static void handle_collection_get(ogs_sbi_stream_t *stream, const char *af_id)
{
    cJSON *array = cJSON_CreateArray();
    nef_res_t *res = NULL;
    char *text = NULL;

    ogs_assert(array);
    ogs_list_for_each(&nef_self()->res_list[NEF_RES_IPTV_CONFIG], res) {
        char *self = NULL, *data = NULL;

        if (!res->body || !res->af_id || strcmp(res->af_id, af_id))
            continue;
        /* the "self" link is in the answer to the reading of all the configurations */
        self = resource_uri(stream, af_id, res->res_id);
        ogs_assert(self);
        data = nef_iptv_af_data(res->body, self);
        ogs_assert(data);
        cJSON_AddItemToArray(array, cJSON_Parse(data));
        ogs_free(data);
        ogs_free(self);
    }
    text = print_json(array);
    cJSON_Delete(array);
    nef_relay_send(stream, OGS_SBI_HTTP_STATUS_OK, NULL, NULL, text);
    ogs_free(text);
}

/*
 * The collection of the AF: GET gives its configurations, POST creates one. An individual configuration: GET, PUT, PATCH and DELETE.
 * Basis: 3GPP TS 29.522 V19.7.0, clauses 5.9.1.2.3 and 5.9.1.3.3.
 */
void nef_iptv_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *method = message->h.method;
    const char *af_id = message->h.resource.component[0], *seg1 = message->h.resource.component[1];
    const char *id = message->h.resource.component[2];
    nef_res_t *res = NULL;

    ogs_assert(stream);

    if (!af_id || !seg1 || strcmp(seg1, NEF_RESOURCE_NAME_IPTV_CONFIGURATIONS) || message->h.resource.component[3]) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Invalid resource name", af_id,
                "RESOURCE_URI_STRUCTURE_NOT_FOUND");
        return;
    }
    if (!nef_af_is_authorized(af_id)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not authorized", NULL, NULL);
        return;
    }

    if (!id) {
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET))
            handle_collection_get(stream, af_id);
        else if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST))
            handle_write(NULL, OP_CREATE, af_id, stream, message, request);
        else
            nef_relay_send_method_not_allowed(stream, message, "GET, POST");
        return;
    }

    if (strcmp(method, OGS_SBI_HTTP_METHOD_GET) && strcmp(method, OGS_SBI_HTTP_METHOD_PUT) &&
        strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) && strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        nef_relay_send_method_not_allowed(stream, message, "GET, PUT, PATCH, DELETE");
        return;
    }
    /* a configuration of another AF is not found */
    res = nef_res_find(NEF_RES_IPTV_CONFIG, id);
    if (!res || !res->body || !res->af_id || strcmp(res->af_id, af_id)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not found", message->h.uri, NULL);
        return;
    }
    if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
        send_data(stream, res, OGS_SBI_HTTP_STATUS_OK, NULL);
        return;
    }
    /* a request while the producers have not answered the one before is not taken */
    if (busy(res)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "A request for the resource is being served", NULL, NULL);
        return;
    }

    if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT)) {
        handle_write(res, OP_REPLACE, af_id, stream, message, request);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        handle_modify(res, stream, message, request);
    } else {
        res->phase = PHASE(0, OP_DELETE);
        start_udr(res, stream);
    }
}
