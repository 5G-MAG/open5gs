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


#include "mbs-data.h"

/* The key that stands for all the groups, or for all the types of data */
#define ALL "ALL"

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, int status, const char *cause, const char *detail)
{
    ogs_error("Request on MBS data is rejected [%d:%s] %s", status, cause ? cause : "", detail);
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, recvmsg, "MBS data request is not accepted", detail, cause));
}

static void send_database_failure(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "SYSTEM_FAILURE", "The database does not work");
}

static void send_json(ogs_sbi_stream_t *stream, int status, const cJSON *body)
{
    ogs_assert(true == ogs_sbi_server_send_json(stream, status, OGS_SBI_CONTENT_JSON_TYPE, NULL, body));
}

/* === Documents === */

/* The documents that a query gives, NULL if the database fails; the query is deleted */
static cJSON *documents_find(const char *collection, cJSON *query)
{
    char *query_text = cJSON_PrintUnformatted(query), *text;
    cJSON *documents = NULL;

    ogs_assert(query_text);
    text = ogs_dbi_document_find(collection, query_text);
    if (text) {
        documents = cJSON_Parse(text);
        if (!documents)
            ogs_error("The documents of %s are not JSON", collection);
        ogs_free(text);
    }
    cJSON_free(query_text);
    cJSON_Delete(query);
    return documents;
}

static cJSON *query_member(const char *name, const char *value)
{
    cJSON *query = cJSON_CreateObject();

    ogs_assert(query);
    cJSON_AddStringToObject(query, name, value);
    return query;
}

/* The documents whose member has one of the values */
static cJSON *query_member_in(const char *name, const cJSON *values)
{
    cJSON *query = cJSON_CreateObject();

    ogs_assert(query);
    cJSON_AddItemToObject(cJSON_AddObjectToObject(query, name), "$in", cJSON_Duplicate(values, 1));
    return query;
}

/* Put the members of an object in the document that a query gives, that is deleted, as the object */
static ogs_dbi_result_e document_set(const char *collection, cJSON *query, cJSON *members)
{
    cJSON *update = cJSON_CreateObject();
    char *query_text = cJSON_PrintUnformatted(query), *update_text;
    ogs_dbi_result_e result;

    ogs_assert(update && query_text);
    cJSON_AddItemToObject(update, "$set", members);
    update_text = cJSON_PrintUnformatted(update);
    ogs_assert(update_text);
    result = ogs_dbi_document_update(collection, query_text, update_text);
    cJSON_free(query_text);
    cJSON_free(update_text);
    cJSON_Delete(query);
    cJSON_Delete(update);
    return result;
}

/* A name that starts with "$" is an operator or a type for the database */
static bool can_be_kept(const cJSON *item)
{
    const cJSON *child = NULL;

    cJSON_ArrayForEach(child, item)
        if ((child->string && *child->string == '$') || !can_be_kept(child))
            return false;
    return true;
}

/* === UEs and groups === */

/*
 * What the parameters are provisioned for: a UE, by its SUPI or one of its GPSIs, or an external group.
 *
 * [Implementation-defined] Jaime (UPV): TS 29.505 V19.6.0 has no resource for the parameters of a group. The pp-data of an external group ID,
 * that a VarUeId can be, has them, and the UEs of the group have the MBS subscription data that results as long as they are in it. Written to
 * each UE, the data of a group would replace that of another group of the UE and would stay when the UE leaves the group.
 */
typedef struct {
    const char *collection;
    cJSON *query;       /* that gives the document */
    cJSON *doc;
} target_t;

static void target_final(target_t *target)
{
    cJSON_Delete(target->query);
    cJSON_Delete(target->doc);
    memset(target, 0, sizeof(*target));
}

/* The member of a subscriber that has an identity of the UE */
static cJSON *query_ue(const char *ue_id)
{
    static const struct {
        const char *prefix, *member;
    } identities[] = {
        { OGS_ID_SUPI_TYPE_IMSI "-", OGS_ID_SUPI_TYPE_IMSI },
        { OGS_ID_GPSI_TYPE_MSISDN "-", OGS_MSISDN_STRING },
        { "extid-", "external_id" },
    };
    int i;

    for (i = 0; i < (int)OGS_ARRAY_SIZE(identities); i++) {
        size_t len = strlen(identities[i].prefix);

        if (!strncmp(ue_id, identities[i].prefix, len) && ue_id[len])
            return query_member(identities[i].member, ue_id + len);
    }
    return NULL;
}

/* False if the database fails; target->doc is NULL if there is no such UE or group */
static bool target_find(target_t *target, const char *id)
{
    cJSON *documents;

    memset(target, 0, sizeof(*target));
    if (ogs_sbi_is_ext_group_id(id)) {
        target->collection = OGS_DBI_MBS_GROUPS;
        target->query = query_member("_id", id);
    } else {
        target->collection = OGS_DBI_SUBSCRIBERS;
        target->query = query_ue(id);
        if (!target->query)
            return true;
    }
    documents = documents_find(target->collection, cJSON_Duplicate(target->query, 1));
    if (!documents) {
        target_final(target);
        return false;
    }
    target->doc = cJSON_DetachItemFromArray(documents, 0);
    cJSON_Delete(documents);
    return true;
}

static void add_gpsi(cJSON *gpsis, const char *type, const cJSON *value)
{
    if (cJSON_IsString(value)) {
        char *gpsi = ogs_msprintf("%s-%s", type, value->valuestring);

        ogs_assert(gpsi);
        cJSON_AddItemToArray(gpsis, cJSON_CreateString(gpsi));
        ogs_free(gpsi);
    }
}

/* The GPSIs of a subscriber: each of its MSISDNs and of its external identifiers */
static cJSON *gpsis_of(const cJSON *subscriber)
{
    const cJSON *msisdn = ogs_sbi_json_get(subscriber, OGS_MSISDN_STRING), *external = ogs_sbi_json_get(subscriber, "external_id");
    const cJSON *item = NULL;
    cJSON *gpsis = cJSON_CreateArray();

    ogs_assert(gpsis);
    add_gpsi(gpsis, OGS_ID_GPSI_TYPE_MSISDN, msisdn);
    cJSON_ArrayForEach(item, msisdn)
        add_gpsi(gpsis, OGS_ID_GPSI_TYPE_MSISDN, item);
    add_gpsi(gpsis, "extid", external);
    cJSON_ArrayForEach(item, external)
        add_gpsi(gpsis, "extid", item);
    return gpsis;
}

/* The groups that have one of the GPSIs, NULL if the database fails */
static cJSON *groups_with(const cJSON *gpsis)
{
    return cJSON_GetArraySize(gpsis) ? documents_find(OGS_DBI_MBS_GROUPS, query_member_in("data.multicastGroupMemb", gpsis)) :
        cJSON_CreateArray();
}

static bool has_string(const cJSON *array, const char *value)
{
    const cJSON *item = NULL;

    cJSON_ArrayForEach(item, array)
        if (cJSON_IsString(item) && !strcmp(item->valuestring, value))
            return true;
    return false;
}

/* === 5MBS subscription data === */

static cJSON *session_find(const cJSON *sessions, const cJSON *id)
{
    cJSON *item = NULL;

    cJSON_ArrayForEach(item, sessions)
        if (ogs_sbi_mbs_session_id_match(item, id))
            return item;
    return NULL;
}

static void session_add(cJSON *sessions, const cJSON *id)
{
    if (!session_find(sessions, id))
        cJSON_AddItemToArray(sessions, cJSON_Duplicate(id, 1));
}

/* What the operator provisioned: each entry has the parts of a TMGI, or is an MbsSessionId */
static void add_subscribed_sessions(cJSON *sessions, const cJSON *subscriber)
{
    const cJSON *entry = NULL;

    cJSON_ArrayForEach(entry, ogs_sbi_json_get(subscriber, OGS_MBS_ALLOWED_SESSION_ID_STRING)) {
        const char *service_id = ogs_sbi_json_get_string(entry, OGS_MBS_SERVICE_ID_STRING);
        ogs_sbi_mbs_session_key_t key;
        cJSON *id;

        if (service_id) {
            const char *mcc = ogs_sbi_json_get_string(entry, OGS_MCC_STRING), *mnc = ogs_sbi_json_get_string(entry, OGS_MNC_STRING);
            cJSON *tmgi, *plmn_id;

            id = cJSON_CreateObject();
            tmgi = cJSON_AddObjectToObject(id, "tmgi");
            plmn_id = cJSON_AddObjectToObject(tmgi, "plmnId");
            cJSON_AddStringToObject(tmgi, "mbsServiceId", service_id);
            cJSON_AddStringToObject(plmn_id, "mcc", mcc ? mcc : "");
            cJSON_AddStringToObject(plmn_id, "mnc", mnc ? mnc : "");
        } else {
            id = cJSON_Duplicate(entry, 1);
        }
        ogs_assert(id);
        if (ogs_sbi_mbs_session_key_parse(&key, id)) {
            session_add(sessions, id);
            ogs_sbi_mbs_session_key_free(&key);
        } else {
            ogs_error("An entry of %s is not an MBS session ID, it is ignored", OGS_MBS_ALLOWED_SESSION_ID_STRING);
        }
        cJSON_Delete(id);
    }
}

/* What the parameters provisioned for the UE, or for one of its groups, give to the UE */
static void add_provisioned_sessions(cJSON *allowed, cJSON *assisted, const cJSON *doc, const cJSON *gpsis)
{
    const cJSON *info = ogs_sbi_json_get(ogs_sbi_json_get(doc, "pp_data"), "5mbsAuthorizationInfo"), *item = NULL;

    cJSON_ArrayForEach(item, ogs_sbi_json_get(info, "5mbsSessionIds"))
        session_add(allowed, item);

    cJSON_ArrayForEach(item, ogs_sbi_json_get(doc, "mbs_assistance")) {
        const cJSON *eligible = ogs_sbi_json_get(item, "assistanceInfo"), *gpsi = NULL;
        bool found = !eligible;

        cJSON_ArrayForEach(gpsi, eligible)
            found = found || (cJSON_IsString(gpsi) && has_string(gpsis, gpsi->valuestring));
        if (found)
            session_add(assisted, ogs_sbi_json_get(item, "mbsSessionId"));
    }
}

/* TS 29.503 V19.7.0 table 6.1.6.2.84-1; NULL if the database fails */
static cJSON *mbs_subscription_data(const cJSON *subscriber)
{
    bool is_allowed = cJSON_IsTrue(ogs_sbi_json_get(subscriber, OGS_MBS_ALLOWED_STRING));
    cJSON *data, *gpsis = gpsis_of(subscriber), *groups;
    cJSON *allowed = cJSON_CreateArray(), *assisted = cJSON_CreateArray();
    const cJSON *group = NULL;

    ogs_assert(allowed && assisted);
    add_subscribed_sessions(allowed, subscriber);
    add_provisioned_sessions(allowed, assisted, subscriber, gpsis);
    groups = groups_with(gpsis);
    if (!groups) {
        cJSON_Delete(gpsis);
        cJSON_Delete(allowed);
        cJSON_Delete(assisted);
        return NULL;
    }
    cJSON_ArrayForEach(group, groups)
        add_provisioned_sessions(allowed, assisted, group, gpsis);
    cJSON_Delete(groups);
    cJSON_Delete(gpsis);

    data = cJSON_CreateObject();
    ogs_assert(data);
    cJSON_AddBoolToObject(data, "mbsAllowed", is_allowed);
    if (is_allowed && cJSON_GetArraySize(allowed))
        cJSON_AddItemToObject(data, "mbsSessionIdList", allowed);
    else
        cJSON_Delete(allowed);
    if (cJSON_GetArraySize(assisted))
        cJSON_AddItemToObject(data, "ueMbsAssistanceInfo", assisted);
    else
        cJSON_Delete(assisted);
    return data;
}

cJSON *udr_mbs_subscription_data(const char *ue_id)
{
    target_t target;
    cJSON *data = NULL;

    ogs_assert(ue_id);
    if (!target_find(&target, ue_id))
        return NULL;
    if (target.doc)
        data = mbs_subscription_data(target.doc);
    target_final(&target);
    if (data) {
        /* as it is received: the generated parser takes a boolean from valueint, that cJSON does not set when it creates one */
        char *text = cJSON_PrintUnformatted(data);

        ogs_assert(text);
        cJSON_Delete(data);
        data = cJSON_Parse(text);
        cJSON_free(text);
    }
    return data;
}

/* === Identities and groups of a UE === */

OpenAPI_list_t *udr_internal_group_ids(const char *ue_id)
{
    target_t target;
    cJSON *gpsis, *groups;
    const cJSON *group = NULL;
    OpenAPI_list_t *ids = NULL;

    ogs_assert(ue_id);
    if (!target_find(&target, ue_id))
        return NULL;
    gpsis = gpsis_of(target.doc);
    groups = groups_with(gpsis);
    cJSON_ArrayForEach(group, groups) {
        const char *id = ogs_sbi_json_get_string(ogs_sbi_json_get(group, "data"), "internalGroupIdentifier");

        if (!id)
            continue;
        if (!ids)
            ids = OpenAPI_list_create();
        ogs_assert(ids);
        OpenAPI_list_add(ids, ogs_strdup(id));
    }
    cJSON_Delete(groups);
    cJSON_Delete(gpsis);
    target_final(&target);
    return ids;
}

/* The SUPI of a subscriber as an array */
static cJSON *supis_of(const cJSON *subscriber)
{
    cJSON *supis = cJSON_CreateArray();

    ogs_assert(supis);
    add_gpsi(supis, OGS_ID_SUPI_TYPE_IMSI, ogs_sbi_json_get(subscriber, OGS_ID_SUPI_TYPE_IMSI));
    return supis;
}

/* TS 29.505 V19.6.0 table 5.4.2.7-1: the SUPI of a GPSI, or the GPSIs of a SUPI */
static cJSON *identity_data(const cJSON *subscriber, const char *id)
{
    bool is_supi = !strncmp(id, OGS_ID_SUPI_TYPE_IMSI "-", strlen(OGS_ID_SUPI_TYPE_IMSI "-"));
    cJSON *data = cJSON_CreateObject(), *list = is_supi ? gpsis_of(subscriber) : supis_of(subscriber);

    ogs_assert(data);
    if (cJSON_GetArraySize(list))
        cJSON_AddItemToObject(data, is_supi ? "gpsiList" : "supiList", list);
    else
        cJSON_Delete(list);
    return data;
}

/* === Provisioned parameters === */

/* An array of MbsSessionId with at least one */
static bool valid_session_ids(const cJSON *ids)
{
    const cJSON *item = NULL;
    ogs_sbi_mbs_session_key_t key;

    if (!cJSON_IsArray(ids) || !cJSON_GetArraySize(ids))
        return false;
    cJSON_ArrayForEach(item, ids) {
        if (!ogs_sbi_mbs_session_key_parse(&key, item))
            return false;
        ogs_sbi_mbs_session_key_free(&key);
    }
    return true;
}

static bool valid_strings(const cJSON *array)
{
    const cJSON *item = NULL;

    if (!cJSON_IsArray(array) || !cJSON_GetArraySize(array))
        return false;
    cJSON_ArrayForEach(item, array)
        if (!cJSON_IsString(item) || !*item->valuestring)
            return false;
    return true;
}

/* TS 29.503 V19.7.0 clauses 6.5.6.2.22 and 6.5.6.2.27; a member that is null is not there */
static bool valid_pp_data(cJSON *pp_data)
{
    const cJSON *authorization, *assistance, *eligible;
    ogs_sbi_mbs_session_key_t key;

    if (cJSON_IsNull(ogs_sbi_json_get(pp_data, "5mbsAuthorizationInfo")))
        cJSON_DeleteItemFromObjectCaseSensitive(pp_data, "5mbsAuthorizationInfo");
    if (cJSON_IsNull(ogs_sbi_json_get(pp_data, "mbsAssistanceInfo")))
        cJSON_DeleteItemFromObjectCaseSensitive(pp_data, "mbsAssistanceInfo");

    authorization = ogs_sbi_json_get(pp_data, "5mbsAuthorizationInfo");
    if (authorization && !valid_session_ids(ogs_sbi_json_get(authorization, "5mbsSessionIds")))
        return false;
    assistance = ogs_sbi_json_get(pp_data, "mbsAssistanceInfo");
    if (assistance) {
        eligible = ogs_sbi_json_get(assistance, "assistanceInfo");
        if ((eligible && !valid_strings(eligible)) || !ogs_sbi_mbs_session_key_parse(&key, ogs_sbi_json_get(assistance, "mbsSessionId")))
            return false;
        ogs_sbi_mbs_session_key_free(&key);
    }
    return can_be_kept(pp_data);
}

/*
 * The MBS assistance information of each MBS session: a PpData has that of one session, that takes the place of what there was for it.
 * [Implementation-defined] Jaime (UPV): what was provisioned for the other sessions stays; the removal of mbsAssistanceInfo removes it all.
 */
static cJSON *updated_assistance(const cJSON *doc, const cJSON *pp_data)
{
    const cJSON *provisioned = ogs_sbi_json_get(pp_data, "mbsAssistanceInfo"), *item = NULL;
    cJSON *assistance = cJSON_CreateArray();

    ogs_assert(assistance);
    if (!provisioned)
        return assistance;
    cJSON_ArrayForEach(item, ogs_sbi_json_get(doc, "mbs_assistance"))
        if (!ogs_sbi_mbs_session_id_match(ogs_sbi_json_get(item, "mbsSessionId"), ogs_sbi_json_get(provisioned, "mbsSessionId")))
            cJSON_AddItemToArray(assistance, cJSON_Duplicate(item, 1));
    cJSON_AddItemToArray(assistance, cJSON_Duplicate(provisioned, 1));
    return assistance;
}

/* The PatchItems of the body, NULL if it has none: the request is answered */
static cJSON *parse_patch(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    const char *type = ogs_sbi_header_get(request->http.headers, OGS_SBI_CONTENT_TYPE);
    cJSON *items;

    if (type && strncmp(type, OGS_SBI_CONTENT_PATCH_TYPE, strlen(OGS_SBI_CONTENT_PATCH_TYPE))) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE, NULL, "The modification is not a JSON Patch");
        return NULL;
    }
    items = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    if (cJSON_IsArray(items) && cJSON_GetArraySize(items) && cJSON_GetArraySize(items) <= OGS_SBI_MAX_NUM_OF_PATCH_ITEM)
        return items;
    cJSON_Delete(items);
    send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MSG_FORMAT", "The body is not an array of PatchItem, or has too many");
    return NULL;
}

/* Do the operations; the PatchResult.report of those that were not done, NULL if all were. fixed is a member that cannot be modified. */
static cJSON *patch_apply(cJSON *target, const cJSON *items, const char *fixed)
{
    const cJSON *item = NULL;
    cJSON *report = NULL, *entry;
    int index = 0;

    cJSON_ArrayForEach(item, items) {
        const char *path = ogs_sbi_json_get_string(item, "path");
        size_t len = fixed ? strlen(fixed) : 0;
        const char *reason = path && fixed && !strncmp(path, fixed, len) && (!path[len] || path[len] == '/') ?
            "The attribute cannot be modified" : ogs_sbi_json_patch(target, item);

        if (reason) {
            char *text = ogs_msprintf("%s [failed operation index: %d]", reason, index);

            ogs_assert(text);
            if (!report)
                report = cJSON_CreateArray();
            entry = cJSON_CreateObject();
            ogs_assert(report && entry);
            cJSON_AddStringToObject(entry, "path", path ? path : "");
            cJSON_AddStringToObject(entry, "reason", text);
            cJSON_AddItemToArray(report, entry);
            ogs_free(text);
        }
        index++;
    }
    return report;
}

/* What was not done can be told, and there is something that was done */
static bool can_be_partial(const cJSON *items, const cJSON *report, ogs_sbi_request_t *request)
{
    const char *features = ogs_sbi_header_get(request->http.params, "supported-features");
    uint64_t low = 0, high = 0;

    if (!features || cJSON_GetArraySize(report) == cJSON_GetArraySize(items))
        return false;
    ogs_sbi_features_from_string(features, &low, &high);
    return OGS_SBI_FEATURES_IS_SET(low, OGS_SBI_NUDR_DR_PATCH_REPORT);
}

/* 204, or the PatchResult of what was not done; the report is deleted */
static void send_patched(ogs_sbi_stream_t *stream, cJSON *report)
{
    cJSON *body;

    if (!report) {
        send_json(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
        return;
    }
    body = cJSON_CreateObject();
    ogs_assert(body);
    cJSON_AddItemToObject(body, "report", report);
    send_json(stream, OGS_SBI_HTTP_STATUS_OK, body);
    cJSON_Delete(body);
}

/* TS 29.505 V19.6.0 clause 5.2.14.3.2 */
static void pp_data_patch(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request, target_t *target)
{
    const cJSON *stored = ogs_sbi_json_get(target->doc, "pp_data"), *before, *after;
    cJSON *items = parse_patch(stream, recvmsg, request), *pp_data, *report, *members;
    ogs_dbi_result_e result;

    if (!items)
        return;
    pp_data = stored ? cJSON_Duplicate(stored, 1) : cJSON_CreateObject();
    ogs_assert(pp_data);
    report = patch_apply(pp_data, items, NULL);
    if (report && !can_be_partial(items, report, request)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_UNPROCESSABLE_CONTENT, "UNPROCESSABLE_REQUEST", "An operation cannot be done");
    } else if (!valid_pp_data(pp_data)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MSG_FORMAT", "The result is not a valid PpData");
    } else {
        members = cJSON_CreateObject();
        ogs_assert(members);
        before = ogs_sbi_json_get(stored, "mbsAssistanceInfo");
        after = ogs_sbi_json_get(pp_data, "mbsAssistanceInfo");
        if (after ? !ogs_sbi_json_is_equal(before, after) : before != NULL)
            cJSON_AddItemToObject(members, "mbs_assistance", updated_assistance(target->doc, pp_data));
        cJSON_AddItemToObject(members, "pp_data", cJSON_Duplicate(pp_data, 1));
        result = document_set(target->collection, cJSON_Duplicate(target->query, 1), members);
        if (result == OGS_DBI_DONE) {
            send_patched(stream, report);
            report = NULL;
        } else {
            send_database_failure(stream, recvmsg);
        }
    }
    cJSON_Delete(report);
    cJSON_Delete(pp_data);
    cJSON_Delete(items);
}

static bool is_method(const ogs_sbi_message_t *recvmsg, const char *method)
{
    return !strcmp(recvmsg->h.method, method);
}

/* The resource of the UE has only the GET method */
static bool check_get(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    if (is_method(recvmsg, OGS_SBI_HTTP_METHOD_GET))
        return true;
    ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, "GET"));
    return false;
}

static void send_not_found(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, const char *id)
{
    send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, ogs_sbi_is_ext_group_id(id) ? "GROUP_IDENTIFIER_NOT_FOUND" : "USER_NOT_FOUND", id);
}

/* .../{ueId}/5mbs-data, pp-data, pp-profile-data and identity-data: TS 29.505 V19.6.0 clauses 5.2.46, 5.2.14, 5.2.14A and 5.2.23 */
static void ue_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    const char *id = recvmsg->h.resource.component[1], *resource = recvmsg->h.resource.component[2];
    bool is_pp_data = !strcmp(resource, OGS_SBI_RESOURCE_NAME_PP_DATA), is_mbs_data = !strcmp(resource, OGS_SBI_RESOURCE_NAME_5MBS_DATA);
    target_t target;
    cJSON *body;

    if (is_pp_data && !is_method(recvmsg, OGS_SBI_HTTP_METHOD_GET) && !is_method(recvmsg, OGS_SBI_HTTP_METHOD_PATCH)) {
        ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, "GET, PATCH"));
        return;
    }
    if (!is_pp_data && !check_get(stream, recvmsg))
        return;
    if (!target_find(&target, id)) {
        send_database_failure(stream, recvmsg);
        return;
    }
    if (!target.doc || (!is_pp_data && ogs_sbi_is_ext_group_id(id))) {
        send_not_found(stream, recvmsg, id);
    } else if (is_mbs_data) {
        body = mbs_subscription_data(target.doc);
        if (body)
            send_json(stream, OGS_SBI_HTTP_STATUS_OK, body);
        else
            send_database_failure(stream, recvmsg);
        cJSON_Delete(body);
    } else if (!strcmp(resource, OGS_SBI_RESOURCE_NAME_IDENTITY_DATA)) {
        /*
         * [Not implemented] Jaime (UPV): the PATCH and the identities of a UE for each AF, that the UDM makes, and the AFs that may read them:
         * the UDM makes none, and the subscribers of the database have none.
         */
        body = identity_data(target.doc, id);
        send_json(stream, OGS_SBI_HTTP_STATUS_OK, body);
        cJSON_Delete(body);
    } else if (is_method(recvmsg, OGS_SBI_HTTP_METHOD_PATCH)) {
        pp_data_patch(stream, recvmsg, request, &target);
    } else {
        const cJSON *data = ogs_sbi_json_get(target.doc, is_pp_data ? "pp_data" : "pp_profile_data");

        body = data ? cJSON_Duplicate(data, 1) : cJSON_CreateObject();
        ogs_assert(body);
        send_json(stream, OGS_SBI_HTTP_STATUS_OK, body);
        cJSON_Delete(body);
    }
    target_final(&target);
}

/* === Multicast MBS groups (TS 29.505 V19.6.0 clauses 5.2.54 to 5.2.57) === */

/* TS 29.571 V19.8.0 table 5.3.2-1, GroupId: ^[A-Fa-f0-9]{8}-[0-9]{3}-[0-9]{2,3}-([A-Fa-f0-9][A-Fa-f0-9]){1,10}$ */
static bool is_group_id(const cJSON *item)
{
    const char *p = cJSON_IsString(item) ? item->valuestring : "";
    size_t mnc, local;

    if (strspn(p, "0123456789abcdefABCDEF") != 8 || p[8] != '-' || strspn(p + 9, "0123456789") != 3 || p[12] != '-')
        return false;
    p += 13;
    mnc = strspn(p, "0123456789");
    if (mnc < 2 || mnc > 3 || p[mnc] != '-')
        return false;
    p += mnc + 1;
    local = strspn(p, "0123456789abcdefABCDEF");
    return local >= 2 && local <= 20 && local % 2 == 0 && !p[local];
}

/* TS 29.503 V19.7.0 table 6.5.6.2.23-1 */
static bool valid_group(const cJSON *data)
{
    const cJSON *af = ogs_sbi_json_get(data, "afInstanceId");

    return valid_strings(ogs_sbi_json_get(data, "multicastGroupMemb")) && (!af || cJSON_IsString(af)) &&
        is_group_id(ogs_sbi_json_get(data, "internalGroupIdentifier"));
}

static void group_put(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request, const char *id)
{
    static const char *const kept[] = { "multicastGroupMemb", "afInstanceId", "internalGroupIdentifier" };
    cJSON *body = request->http.content ? cJSON_Parse(request->http.content) : NULL, *doc, *data;
    char *text, *location;
    ogs_sbi_header_t header;
    ogs_dbi_result_e result;
    int i;

    if (!valid_group(body)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MSG_FORMAT", "The body is not a valid MulticastMbsGroupMemb");
        cJSON_Delete(body);
        return;
    }
    doc = query_member("_id", id);
    data = cJSON_AddObjectToObject(doc, "data");
    for (i = 0; i < (int)OGS_ARRAY_SIZE(kept); i++)
        if (ogs_sbi_json_get(body, kept[i]))
            cJSON_AddItemToObject(data, kept[i], cJSON_Duplicate(ogs_sbi_json_get(body, kept[i]), 1));
    text = cJSON_PrintUnformatted(doc);
    ogs_assert(text);
    result = ogs_dbi_document_insert(OGS_DBI_MBS_GROUPS, text);
    if (result == OGS_DBI_DONE) {
        memset(&header, 0, sizeof(header));
        header.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
        header.api.version = (char *)OGS_SBI_API_V1;
        for (i = 0; i < 4; i++)
            header.resource.component[i] = recvmsg->h.resource.component[i];
        location = ogs_sbi_server_uri(ogs_sbi_server_from_stream(stream), &header);
        ogs_assert(location);
        ogs_assert(true == ogs_sbi_server_send_json(stream, OGS_SBI_HTTP_STATUS_CREATED, OGS_SBI_CONTENT_JSON_TYPE, location, data));
        ogs_free(location);
    } else if (result == OGS_DBI_EXISTS) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_FORBIDDEN, "CREATION_NOT_ALLOWED", "The group exists");
    } else {
        send_database_failure(stream, recvmsg);
    }
    cJSON_free(text);
    cJSON_Delete(doc);
    cJSON_Delete(body);
}

static void group_patch(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request, target_t *target)
{
    cJSON *items = parse_patch(stream, recvmsg, request), *data, *report, *members;

    if (!items)
        return;
    data = cJSON_Duplicate(ogs_sbi_json_get(target->doc, "data"), 1);
    ogs_assert(data);
    report = patch_apply(data, items, "/internalGroupIdentifier");
    if (report && !can_be_partial(items, report, request)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_FORBIDDEN, "MODIFICATION_NOT_ALLOWED",
                ogs_sbi_json_get_string(cJSON_GetArrayItem(report, 0), "path"));
    } else if (!valid_group(data) || !can_be_kept(data)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MSG_FORMAT", "The result is not a valid MulticastMbsGroupMemb");
    } else {
        members = cJSON_CreateObject();
        ogs_assert(members);
        cJSON_AddItemToObject(members, "data", cJSON_Duplicate(data, 1));
        if (document_set(target->collection, cJSON_Duplicate(target->query, 1), members) == OGS_DBI_DONE) {
            send_patched(stream, report);
            report = NULL;
        } else {
            send_database_failure(stream, recvmsg);
        }
    }
    cJSON_Delete(report);
    cJSON_Delete(data);
    cJSON_Delete(items);
}

static void group_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    const char *id = recvmsg->h.resource.component[3];
    target_t target;
    ogs_dbi_result_e result;
    char *query;

    if (!ogs_sbi_is_ext_group_id(id)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "GROUP_IDENTIFIER_NOT_FOUND", "It is not an external group ID");
        return;
    }
    if (is_method(recvmsg, OGS_SBI_HTTP_METHOD_PUT)) {
        group_put(stream, recvmsg, request, id);
        return;
    }
    if (is_method(recvmsg, OGS_SBI_HTTP_METHOD_DELETE)) {
        cJSON *selector = query_member("_id", id);

        query = cJSON_PrintUnformatted(selector);
        ogs_assert(query);
        result = ogs_dbi_document_delete(OGS_DBI_MBS_GROUPS, query);
        cJSON_free(query);
        cJSON_Delete(selector);
        if (result == OGS_DBI_DONE)
            send_json(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
        else if (result == OGS_DBI_NOT_FOUND)
            send_not_found(stream, recvmsg, id);
        else
            send_database_failure(stream, recvmsg);
        return;
    }
    if (!is_method(recvmsg, OGS_SBI_HTTP_METHOD_GET) && !is_method(recvmsg, OGS_SBI_HTTP_METHOD_PATCH)) {
        ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, "DELETE, GET, PATCH, PUT"));
        return;
    }
    if (!target_find(&target, id)) {
        send_database_failure(stream, recvmsg);
        return;
    }
    if (!target.doc)
        send_not_found(stream, recvmsg, id);
    else if (is_method(recvmsg, OGS_SBI_HTTP_METHOD_PATCH))
        group_patch(stream, recvmsg, request, &target);
    else
        send_json(stream, OGS_SBI_HTTP_STATUS_OK, ogs_sbi_json_get(target.doc, "data"));
    target_final(&target);
}

/* The items of a query parameter that is an array: "a,b" */
static cJSON *query_array(ogs_sbi_request_t *request, const char *name)
{
    const char *value = ogs_sbi_header_get(request->http.params, name);
    cJSON *array = cJSON_CreateArray();
    char *copy, *saveptr = NULL, *item;

    ogs_assert(array);
    if (!value)
        return array;
    copy = ogs_strdup(value);
    ogs_assert(copy);
    for (item = ogs_strtok_r(copy, ",", &saveptr); item; item = ogs_strtok_r(NULL, ",", &saveptr))
        cJSON_AddItemToArray(array, cJSON_CreateString(item));
    ogs_free(copy);
    return array;
}

/* The groups by their external group ID; all if there is no query. The query is deleted. */
static void send_groups(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, cJSON *query)
{
    cJSON *groups = documents_find(OGS_DBI_MBS_GROUPS, query), *body;
    const cJSON *group = NULL;

    if (!groups) {
        send_database_failure(stream, recvmsg);
        return;
    }
    body = cJSON_CreateObject();
    ogs_assert(body);
    cJSON_ArrayForEach(group, groups)
        if (ogs_sbi_json_get_string(group, "_id"))
            cJSON_AddItemToObject(body, ogs_sbi_json_get_string(group, "_id"), cJSON_Duplicate(ogs_sbi_json_get(group, "data"), 1));
    send_json(stream, OGS_SBI_HTTP_STATUS_OK, body);
    cJSON_Delete(body);
    cJSON_Delete(groups);
}

/* The UeIds of the members of a group; NULL if the database fails */
static cJSON *group_members(const cJSON *group)
{
    cJSON *members = cJSON_CreateArray(), *member;
    const cJSON *gpsi = NULL;
    target_t target;

    ogs_assert(members);
    cJSON_ArrayForEach(gpsi, ogs_sbi_json_get(group, "multicastGroupMemb")) {
        if (!target_find(&target, gpsi->valuestring)) {
            cJSON_Delete(members);
            return NULL;
        }
        /* it can be that the member is not a subscriber any more */
        if (target.doc && ogs_sbi_json_get_string(target.doc, OGS_ID_SUPI_TYPE_IMSI)) {
            cJSON *supis = supis_of(target.doc);

            member = cJSON_CreateObject();
            ogs_assert(member);
            cJSON_AddStringToObject(member, "supi", cJSON_GetArrayItem(supis, 0)->valuestring);
            cJSON_AddItemToObject(member, "gpsiList", gpsis_of(target.doc));
            cJSON_AddItemToArray(members, member);
            cJSON_Delete(supis);
        }
        target_final(&target);
    }
    return members;
}

/*
 * TS 29.505 V19.6.0 clause 5.2.33. The parameter is ext-group-id, as in the OpenAPI file and in the text of the clause; the name in the
 * table, ext-groud-id, is a misprint.
 */
static void group_identifiers_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    const char *external = ogs_sbi_header_get(request->http.params, "ext-group-id");
    const char *internal = ogs_sbi_header_get(request->http.params, "int-group-id");
    const char *with_members = ogs_sbi_header_get(request->http.params, "ue-id-ind");
    cJSON *documents, *body, *members = NULL;
    const cJSON *document;

    if (!check_get(stream, recvmsg))
        return;
    if (!external == !internal) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_QUERY_PARAM_MISSING", "Either ext-group-id or int-group-id is needed");
        return;
    }
    documents = documents_find(OGS_DBI_MBS_GROUPS, external ? query_member("_id", external) : query_member("data.internalGroupIdentifier", internal));
    document = cJSON_GetArrayItem(documents, 0);
    if (document && with_members && !strcmp(with_members, "true"))
        members = group_members(ogs_sbi_json_get(document, "data"));
    if (!documents || (document && with_members && !strcmp(with_members, "true") && !members)) {
        send_database_failure(stream, recvmsg);
    } else if (!document) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "GROUP_IDENTIFIER_NOT_FOUND", external ? external : internal);
    } else {
        body = cJSON_CreateObject();
        ogs_assert(body);
        if (external)
            cJSON_AddItemToObject(body, "intGroupId", cJSON_Duplicate(ogs_sbi_json_get(ogs_sbi_json_get(document, "data"), "internalGroupIdentifier"), 1));
        else
            cJSON_AddItemToObject(body, "extGroupId", cJSON_Duplicate(ogs_sbi_json_get(document, "_id"), 1));
        if (cJSON_GetArraySize(members)) {
            cJSON_AddItemToObject(body, "ueIdList", members);
            members = NULL;
        }
        send_json(stream, OGS_SBI_HTTP_STATUS_OK, body);
        cJSON_Delete(body);
    }
    cJSON_Delete(members);
    cJSON_Delete(documents);
}

/* Pp5gMbsGroupProfileData; without allowedMbsInfos every AF may manage the groups */
static void send_group_profiles(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    cJSON *ids = query_array(request, "ext-group-ids"), *documents, *body, *infos;
    const cJSON *document = NULL;

    if (cJSON_GetArraySize(ids))
        cJSON_AddItemToArray(ids, cJSON_CreateString(ALL));
    documents = documents_find(OGS_DBI_MBS_GROUP_PROFILES, cJSON_GetArraySize(ids) ? query_member_in("_id", ids) : cJSON_CreateObject());
    cJSON_Delete(ids);
    if (!documents) {
        send_database_failure(stream, recvmsg);
        return;
    }
    body = cJSON_CreateObject();
    infos = cJSON_CreateObject();
    ogs_assert(body && infos);
    cJSON_ArrayForEach(document, documents) {
        const cJSON *allowed = ogs_sbi_json_get(document, "allowed_mbs_infos");

        if (ogs_sbi_json_get_string(document, "_id") && cJSON_IsArray(allowed))
            cJSON_AddItemToObject(infos, ogs_sbi_json_get_string(document, "_id"), cJSON_Duplicate(allowed, 1));
    }
    if (cJSON_GetArraySize(infos))
        cJSON_AddItemToObject(body, "allowedMbsInfos", infos);
    else
        cJSON_Delete(infos);
    send_json(stream, OGS_SBI_HTTP_STATUS_OK, body);
    cJSON_Delete(body);
    cJSON_Delete(documents);
}

static void groups_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    const char *resource = recvmsg->h.resource.component[3];
    cJSON *values;

    if (resource && strcmp(resource, OGS_SBI_RESOURCE_NAME_INTERNAL) && strcmp(resource, OGS_SBI_RESOURCE_NAME_PP_PROFILE_DATA)) {
        group_handle(stream, recvmsg, request);
    } else if (!check_get(stream, recvmsg)) {
        return;
    } else if (!resource) {
        values = query_array(request, "gpsis");
        send_groups(stream, recvmsg, cJSON_GetArraySize(values) ? query_member_in("data.multicastGroupMemb", values) : cJSON_CreateObject());
        cJSON_Delete(values);
    } else if (!strcmp(resource, OGS_SBI_RESOURCE_NAME_PP_PROFILE_DATA)) {
        send_group_profiles(stream, recvmsg, request);
    } else {
        values = query_array(request, "internal-group-ids");
        if (cJSON_GetArraySize(values))
            send_groups(stream, recvmsg, query_member_in("data.internalGroupIdentifier", values));
        else
            send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_QUERY_PARAM_MISSING", "No [internal-group-ids]");
        cJSON_Delete(values);
    }
}

/* === Policy control data of the MBS sessions (TS 29.519 V19.9.0 clause 5.2.16) === */

/* The {polSessionId} is an MbsSessPolDataId */
static bool same_pol_session(const cJSON *a, const cJSON *b)
{
    const char *app_a = ogs_sbi_json_get_string(a, "afAppId"), *app_b = ogs_sbi_json_get_string(b, "afAppId");

    if (app_a || app_b)
        return app_a && app_b && !strcmp(app_a, app_b);
    return ogs_sbi_mbs_session_id_match(ogs_sbi_json_get(a, "mbsSessionId"), ogs_sbi_json_get(b, "mbsSessionId"));
}

static void session_policy_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg)
{
    const char *text = recvmsg->h.resource.component[2];
    cJSON *id = text ? cJSON_Parse(text) : NULL, *documents;
    const cJSON *document = NULL, *data = NULL;

    if (!check_get(stream, recvmsg)) {
        cJSON_Delete(id);
        return;
    }
    if (!cJSON_IsObject(id)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "RESOURCE_URI_STRUCTURE_NOT_FOUND", "The polSessionId is not an MbsSessPolDataId");
        cJSON_Delete(id);
        return;
    }
    documents = documents_find(OGS_DBI_MBS_SESSION_POLICIES, cJSON_CreateObject());
    if (!documents) {
        send_database_failure(stream, recvmsg);
        cJSON_Delete(id);
        return;
    }
    cJSON_ArrayForEach(document, documents) {
        if (same_pol_session(ogs_sbi_json_get(document, "session"), id)) {
            data = ogs_sbi_json_get(document, "data");
            break;
        }
    }
    if (cJSON_IsObject(data))
        send_json(stream, OGS_SBI_HTTP_STATUS_OK, data);
    else
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "DATA_NOT_FOUND", "There is no policy control data of the MBS session");
    cJSON_Delete(documents);
    cJSON_Delete(id);
}

/* === Requests === */

bool udr_mbs_data_is_resource(const ogs_sbi_message_t *recvmsg)
{
    static const char *const ue_resources[] = {
        OGS_SBI_RESOURCE_NAME_5MBS_DATA, OGS_SBI_RESOURCE_NAME_PP_DATA, OGS_SBI_RESOURCE_NAME_PP_PROFILE_DATA,
        OGS_SBI_RESOURCE_NAME_IDENTITY_DATA
    };
    const char *const *component;
    int i;

    ogs_assert(recvmsg);
    component = (const char *const *)recvmsg->h.resource.component;
    if (!component[0] || !component[1])
        return false;
    if (!strcmp(component[0], OGS_SBI_RESOURCE_NAME_POLICY_DATA))
        return !strcmp(component[1], OGS_SBI_RESOURCE_NAME_MBS_SESSION_POL_DATA);
    if (strcmp(component[0], OGS_SBI_RESOURCE_NAME_SUBSCRIPTION_DATA) || !component[2])
        return false;
    if (!strcmp(component[1], OGS_SBI_RESOURCE_NAME_GROUP_DATA))
        return !strcmp(component[2], OGS_SBI_RESOURCE_NAME_MBS_GROUP_MEMBERSHIP) ||
            !strcmp(component[2], OGS_SBI_RESOURCE_NAME_GROUP_IDENTIFIERS);
    for (i = 0; i < (int)OGS_ARRAY_SIZE(ue_resources); i++)
        if (!strcmp(component[2], ue_resources[i]))
            return true;
    return false;
}

void udr_mbs_data_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    ogs_assert(stream);
    ogs_assert(recvmsg);
    ogs_assert(request);

    /* only the groups have one more */
    if (recvmsg->h.resource.component[3] && (recvmsg->h.resource.component[4] || strcmp(recvmsg->h.resource.component[2],
                    OGS_SBI_RESOURCE_NAME_MBS_GROUP_MEMBERSHIP) != 0)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "RESOURCE_URI_STRUCTURE_NOT_FOUND", recvmsg->h.resource.component[3]);
        return;
    }
    if (!strcmp(recvmsg->h.resource.component[0], OGS_SBI_RESOURCE_NAME_POLICY_DATA))
        session_policy_handle(stream, recvmsg);
    else if (!strcmp(recvmsg->h.resource.component[2], OGS_SBI_RESOURCE_NAME_GROUP_IDENTIFIERS))
        group_identifiers_handle(stream, recvmsg, request);
    else if (!strcmp(recvmsg->h.resource.component[1], OGS_SBI_RESOURCE_NAME_GROUP_DATA))
        groups_handle(stream, recvmsg, request);
    else
        ue_handle(stream, recvmsg, request);
}
