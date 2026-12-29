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

#include "application-data.h"

typedef struct {
    ogs_sbi_stream_t *stream;
    ogs_sbi_message_t *recvmsg;
    ogs_sbi_request_t *request;
    const char *id;     /* of the resource, NULL if it is the collection */
} target_t;

static void iptv_handle(target_t *target);
static void subscription_handle(target_t *target);

void udr_application_data_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    target_t target = { stream, recvmsg, request, NULL };
    const char *resource;

    ogs_assert(stream);
    ogs_assert(recvmsg);
    ogs_assert(request);

    resource = recvmsg->h.resource.component[1];
    target.id = recvmsg->h.resource.component[2];
    if (resource && !recvmsg->h.resource.component[3]) {
        if (!strcmp(resource, OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA)) {
            iptv_handle(&target);
            return;
        }
        if (!strcmp(resource, OGS_SBI_RESOURCE_NAME_SUBS_TO_NOTIFY)) {
            subscription_handle(&target);
            return;
        }
    }
    ogs_error("Unknown application data [%s]", resource ? resource : "");
    ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, recvmsg, "Unknown application data",
                resource, "RESOURCE_URI_STRUCTURE_NOT_FOUND"));
}

/* === Answers === */

static void send_error(target_t *target, int status, const char *cause, const char *detail)
{
    ogs_error("Request on application data is rejected [%d:%s] %s", status, cause, detail);
    ogs_assert(true == ogs_sbi_server_send_error(target->stream, status, target->recvmsg, "Application data request is not accepted", detail,
                cause));
}

static void send_database_failure(target_t *target)
{
    send_error(target, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "SYSTEM_FAILURE", "The database does not work");
}

static void send_not_found(target_t *target, const char *cause)
{
    send_error(target, OGS_SBI_HTTP_STATUS_NOT_FOUND, cause, target->id);
}

static void send_body(target_t *target, int status, const char *location, const cJSON *body)
{
    ogs_assert(true == ogs_sbi_server_send_json(target->stream, status, OGS_SBI_CONTENT_JSON_TYPE, location, body));
}

/* The URI of an individual resource, to be freed */
static char *resource_uri(target_t *target, const char *resource, const char *id)
{
    ogs_sbi_header_t header;
    char *uri;

    memset(&header, 0, sizeof(header));
    header.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    header.api.version = (char *)OGS_SBI_API_V1;
    header.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_APPLICATION_DATA;
    header.resource.component[1] = (char *)resource;
    header.resource.component[2] = (char *)id;
    uri = ogs_sbi_server_uri(ogs_sbi_server_from_stream(target->stream), &header);
    ogs_assert(uri);
    return uri;
}

/* The body as an object, NULL if it is not one: the request is answered */
static cJSON *parse_body(target_t *target)
{
    cJSON *body = target->request->http.content ? cJSON_Parse(target->request->http.content) : NULL;

    if (cJSON_IsObject(body))
        return body;
    cJSON_Delete(body);
    send_error(target, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MSG_FORMAT", "The body is not a JSON object");
    return NULL;
}

/* === Documents: { _id: the identifier of the resource, data: its representation } === */

/* A name that starts with "$" is an operator or a type for the database */
static bool can_be_kept(const cJSON *item)
{
    const cJSON *child = NULL;

    cJSON_ArrayForEach(child, item)
        if ((child->string && *child->string == '$') || !can_be_kept(child))
            return false;
    return true;
}

/* The documents that a query gives, NULL if the database fails; the query is deleted */
static cJSON *documents_find(const char *collection, cJSON *query)
{
    char *query_text = cJSON_PrintUnformatted(query), *text;
    cJSON *documents = NULL;

    ogs_assert(query_text);
    text = ogs_dbi_document_find(collection, query_text);
    if (text) {
        documents = cJSON_Parse(text);
        ogs_free(text);
    }
    cJSON_free(query_text);
    cJSON_Delete(query);
    return documents;
}

static cJSON *query_id(const char *id)
{
    cJSON *query = cJSON_CreateObject();

    ogs_assert(query);
    cJSON_AddStringToObject(query, "_id", id);
    return query;
}

/* False if the database fails. The data of the resource is to be deleted; NULL if there is none. */
static bool document_get(const char *collection, const char *id, cJSON **data)
{
    cJSON *documents = documents_find(collection, query_id(id));

    *data = NULL;
    if (!documents)
        return false;
    *data = cJSON_DetachItemFromObjectCaseSensitive(cJSON_GetArrayItem(documents, 0), "data");
    cJSON_Delete(documents);
    return true;
}

/* Put the data in a new document, or in the one that there is */
static bool document_put(const char *collection, const char *id, const cJSON *data, bool is_new)
{
    cJSON *document = is_new ? query_id(id) : cJSON_CreateObject(), *query = query_id(id), *members = document;
    char *text, *query_text;
    ogs_dbi_result_e result;

    ogs_assert(document);
    if (!is_new)
        members = cJSON_AddObjectToObject(document, "$set");
    cJSON_AddItemToObject(members, "data", cJSON_Duplicate(data, 1));
    text = cJSON_PrintUnformatted(document);
    query_text = cJSON_PrintUnformatted(query);
    ogs_assert(text && query_text);
    result = is_new ? ogs_dbi_document_insert(collection, text) : ogs_dbi_document_update(collection, query_text, text);
    cJSON_free(text);
    cJSON_free(query_text);
    cJSON_Delete(query);
    cJSON_Delete(document);
    return result == OGS_DBI_DONE;
}

static ogs_dbi_result_e document_delete(const char *collection, const char *id)
{
    cJSON *query = query_id(id);
    char *query_text = cJSON_PrintUnformatted(query);
    ogs_dbi_result_e result;

    ogs_assert(query_text);
    result = ogs_dbi_document_delete(collection, query_text);
    cJSON_free(query_text);
    cJSON_Delete(query);
    return result;
}

/* === Filters === */

static bool has_string(const cJSON *array, const char *value)
{
    const cJSON *item = NULL;

    cJSON_ArrayForEach(item, array)
        if (value && cJSON_IsString(item) && !ogs_strcasecmp(item->valuestring, value))
            return true;
    return false;
}

static bool has_snssai(const cJSON *array, const cJSON *value)
{
    const cJSON *item = NULL;
    ogs_s_nssai_t a, b;

    if (!ogs_sbi_snssai_parse(&a, value))
        return false;
    cJSON_ArrayForEach(item, array)
        if (ogs_sbi_snssai_parse(&b, item) && a.sst == b.sst && a.sd.v == b.sd.v)
            return true;
    return false;
}

/*
 * An IPTV configuration has one of the values of each array that is there: the names of the arrays in the query of a retrieval or in a
 * DataFilter (TS 29.519 V19.9.0 clauses 6.2.11.3.1 and 6.4.2.12)
 */
static bool iptv_matches(const cJSON *data, const cJSON *dnns, const cJSON *snssais, const cJSON *supis, const cJSON *groups,
        const cJSON *applications)
{
    return (!dnns || has_string(dnns, ogs_sbi_json_get_string(data, "dnn"))) &&
        (!snssais || has_snssai(snssais, ogs_sbi_json_get(data, "snssai"))) &&
        (!supis || has_string(supis, ogs_sbi_json_get_string(data, "supi"))) &&
        (!groups || has_string(groups, ogs_sbi_json_get_string(data, "interGroupId"))) &&
        (!applications || has_string(applications, ogs_sbi_json_get_string(data, "afAppId")));
}

/* A subscription is for the changes of an IPTV configuration */
static bool subscription_matches(const cJSON *subscription, const cJSON *data)
{
    const cJSON *filters = ogs_sbi_json_get(subscription, "dataFilters"), *filter = NULL;

    if (!data)
        return false;
    if (!filters)
        return true;
    cJSON_ArrayForEach(filter, filters) {
        const char *type = ogs_sbi_json_get_string(filter, "dataInd");

        if (type && !strcmp(type, "IPTV") &&
            iptv_matches(data, ogs_sbi_json_get(filter, "dnns"), ogs_sbi_json_get(filter, "snssais"), ogs_sbi_json_get(filter, "supis"),
                ogs_sbi_json_get(filter, "internalGroupIds"), ogs_sbi_json_get(filter, "appIds")))
            return true;
    }
    return false;
}

/* === Notifications (TS 29.504 V19.8.0 clause 5.2.2.8) === */

static bool has_expired(const cJSON *subscription)
{
    const char *expiry = ogs_sbi_json_get_string(subscription, "expiry");
    ogs_time_t time;

    return expiry && ogs_sbi_time_from_string(&time, (char *)expiry) && time <= ogs_time_now();
}

static ogs_sbi_client_t *client_from_uri(const char *uri)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;

    if (ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port, &addr, &addr6, (char *)uri) && scheme != OpenAPI_uri_scheme_NULL) {
        client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client)
            client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
    }
    if (fqdn)
        ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);
    return client;
}

/*
 * [Implementation-defined] Jaime (UPV): the subscription of a consumer that answers that it does not know it is removed. The consumer was
 * restarted, and there would be a notification for it at every change.
 */
static int notification_answered(int status, ogs_sbi_response_t *response, void *data)
{
    char *subscription_id = data;

    if (status != OGS_OK || !response) {
        ogs_warn("No answer to the notification of the subscription [%s]", subscription_id);
    } else {
        if (response->status == OGS_SBI_HTTP_STATUS_NOT_FOUND) {
            ogs_warn("The consumer does not know the subscription [%s]: it is removed", subscription_id);
            document_delete(OGS_DBI_APPLICATION_DATA_SUBSCRIPTIONS, subscription_id);
        } else if (response->status >= 300) {
            ogs_error("The consumer does not accept the notification of the subscription [%s:%d]", subscription_id, response->status);
        }
    }
    if (response)
        ogs_sbi_response_free(response);
    ogs_free(subscription_id);
    return OGS_OK;
}

static void notify(const char *subscription_id, const cJSON *subscription, const char *uri, const cJSON *data)
{
    const char *notification_uri = ogs_sbi_json_get_string(subscription, "notificationUri");
    const char *correlation = ogs_sbi_json_get_string(subscription, "notifId");
    ogs_sbi_client_t *client = notification_uri ? client_from_uri(notification_uri) : NULL;
    ogs_sbi_request_t *request;
    cJSON *body, *change;
    char *text, *context;

    if (!client) {
        ogs_error("Cannot notify the subscription [%s] at [%s]", subscription_id, notification_uri ? notification_uri : "");
        return;
    }
    body = cJSON_CreateArray();
    change = cJSON_CreateObject();
    ogs_assert(body && change);
    cJSON_AddItemToArray(body, change);
    if (data)
        cJSON_AddItemToObject(change, "iptvConfigData", cJSON_Duplicate(data, 1));
    cJSON_AddStringToObject(change, "resUri", uri);
    if (correlation)
        cJSON_AddStringToObject(change, "notifId", correlation);
    text = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);

    request = ogs_sbi_request_new();
    ogs_assert(request && text);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_POST);
    request->h.uri = ogs_strdup(notification_uri);
    request->http.content = ogs_strdup(text);
    ogs_assert(request->h.method && request->h.uri && request->http.content);
    request->http.content_length = strlen(text);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_ACCEPT, OGS_SBI_CONTENT_PROBLEM_TYPE);
    /* an SCP on the way asks for it */
    ogs_sbi_header_set(request->http.headers, OGS_SBI_USER_AGENT, OpenAPI_nf_type_ToString(OpenAPI_nf_type_UDR));
    cJSON_free(text);

    context = ogs_strdup(subscription_id);
    ogs_assert(context);
    if (!ogs_sbi_send_request_to_client(client, notification_answered, request, context)) {
        ogs_error("Cannot notify the subscription [%s]", subscription_id);
        ogs_free(context);
    }
    ogs_sbi_request_free(request);
}

/*
 * An IPTV configuration was created (there was none before), modified or deleted (there is none after)
 *
 * TS 29.519 V19.9.0 table 6.4.2.11-1: “For notifying deletion, only resUri shall be provided in the ApplicationDataChangeNotif data type.”
 */
static void iptv_changed(const char *uri, const cJSON *before, const cJSON *after)
{
    cJSON *subscriptions = documents_find(OGS_DBI_APPLICATION_DATA_SUBSCRIPTIONS, cJSON_CreateObject());
    const cJSON *document = NULL;

    if (!subscriptions) {
        ogs_error("The subscriptions to the application data cannot be read: the change of [%s] is not notified", uri);
        return;
    }
    cJSON_ArrayForEach(document, subscriptions) {
        const cJSON *subscription = ogs_sbi_json_get(document, "data");
        const char *id = ogs_sbi_json_get_string(document, "_id");

        if (!id)
            continue;
        if (has_expired(subscription))
            document_delete(OGS_DBI_APPLICATION_DATA_SUBSCRIPTIONS, id);
        else if (subscription_matches(subscription, before) || subscription_matches(subscription, after))
            notify(id, subscription, uri, after);
    }
    cJSON_Delete(subscriptions);
}

/* === IPTV configurations (TS 29.519 V19.9.0 clauses 6.2.11 and 6.2.12) === */

/* The items of a query parameter that is an array, NULL if it is not there: "a,b", or JSON if they are objects */
static cJSON *query_array(target_t *target, const char *name, bool is_json)
{
    const char *value = ogs_sbi_header_get(target->request->http.params, name);
    cJSON *array;
    char *copy, *saveptr = NULL, *item;

    if (!value)
        return NULL;
    if (is_json) {
        array = cJSON_Parse(value);
        return array ? array : cJSON_CreateNull();
    }
    array = cJSON_CreateArray();
    copy = ogs_strdup(value);
    ogs_assert(array && copy);
    for (item = ogs_strtok_r(copy, ",", &saveptr); item; item = ogs_strtok_r(NULL, ",", &saveptr))
        cJSON_AddItemToArray(array, cJSON_CreateString(item));
    ogs_free(copy);
    return array;
}

static void add_condition(cJSON *query, const char *member, const cJSON *values)
{
    if (values)
        cJSON_AddItemToObject(cJSON_AddObjectToObject(query, member), "$in", cJSON_Duplicate(values, 1));
}

static void iptv_get_all(target_t *target)
{
    cJSON *ids = query_array(target, "config-ids", false), *dnns = query_array(target, "dnns", false);
    cJSON *snssais = query_array(target, "snssais", true), *supis = query_array(target, "supis", false);
    cJSON *groups = query_array(target, "inter-group-ids", false), *query, *documents, *body, *data;
    const cJSON *document = NULL;

    if (!ids && !dnns && !snssais && !supis && !groups && !ogs_sbi_header_get(target->request->http.params, "supp-feat")) {
        send_error(target, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "MANDATORY_QUERY_PARAM_MISSING", "There is no query parameter");
    } else if (snssais && !cJSON_IsArray(snssais)) {
        send_error(target, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "OPTIONAL_QUERY_PARAM_INCORRECT", "snssais is not an array of Snssai");
    } else {
        query = cJSON_CreateObject();
        body = cJSON_CreateArray();
        ogs_assert(query && body);
        add_condition(query, "_id", ids);
        add_condition(query, "data.supi", supis);
        add_condition(query, "data.interGroupId", groups);
        documents = documents_find(OGS_DBI_IPTV_CONFIGURATIONS, query);
        cJSON_ArrayForEach(document, documents) {
            const char *id = ogs_sbi_json_get_string(document, "_id");
            char *uri;

            if (!id || !iptv_matches(ogs_sbi_json_get(document, "data"), dnns, snssais, NULL, NULL, NULL))
                continue;
            data = cJSON_Duplicate(ogs_sbi_json_get(document, "data"), 1);
            uri = resource_uri(target, OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA, id);
            cJSON_AddStringToObject(data, "resUri", uri);
            ogs_free(uri);
            cJSON_AddItemToArray(body, data);
        }
        if (documents)
            send_body(target, OGS_SBI_HTTP_STATUS_OK, NULL, body);
        else
            send_database_failure(target);
        cJSON_Delete(body);
        cJSON_Delete(documents);
    }
    cJSON_Delete(ids);
    cJSON_Delete(dnns);
    cJSON_Delete(snssais);
    cJSON_Delete(supis);
    cJSON_Delete(groups);
}

static bool is_name(const cJSON *item)
{
    return cJSON_IsString(item) && *item->valuestring;
}

/* TS 29.519 V19.9.0 clause 6.4.2.9: why it is not a valid IptvConfigData, NULL if it is */
static const char *invalid_iptv(const cJSON *data)
{
    const cJSON *supi = ogs_sbi_json_get(data, "supi"), *group = ogs_sbi_json_get(data, "interGroupId");
    const cJSON *dnn = ogs_sbi_json_get(data, "dnn"), *snssai = ogs_sbi_json_get(data, "snssai");
    ogs_s_nssai_t s_nssai;

    if (!supi == !group || !is_name(supi ? supi : group))
        return "Either supi or interGroupId is needed";
    if (!is_name(ogs_sbi_json_get(data, "afAppId")))
        return "There is no afAppId";
    if ((dnn && !is_name(dnn)) || (snssai && !ogs_sbi_snssai_parse(&s_nssai, snssai)))
        return "The dnn or the snssai is not valid";
    if (!ogs_sbi_multicast_access_controls_are_valid(ogs_sbi_json_get(data, "multiAccCtrls")))
        return "multiAccCtrls is not valid";
    return can_be_kept(data) ? NULL : "A name cannot be stored";
}

/* Store the configuration in place of the one before, if there was one, and tell the subscribers; the data is deleted */
static void iptv_store(target_t *target, const cJSON *before, cJSON *data)
{
    const char *problem;
    char *uri;

    cJSON_DeleteItemFromObjectCaseSensitive(data, "resUri");
    cJSON_DeleteItemFromObjectCaseSensitive(data, "suppFeat");
    problem = invalid_iptv(data);
    if (problem) {
        send_error(target, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MSG_FORMAT", problem);
    } else if (!document_put(OGS_DBI_IPTV_CONFIGURATIONS, target->id, data, !before)) {
        send_database_failure(target);
    } else {
        /* the request and its stream end with the answer */
        uri = resource_uri(target, OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA, target->id);
        send_body(target, before ? OGS_SBI_HTTP_STATUS_OK : OGS_SBI_HTTP_STATUS_CREATED, before ? NULL : uri, data);
        if (!before || !ogs_sbi_json_is_equal(before, data))
            iptv_changed(uri, before, data);
        ogs_free(uri);
    }
    cJSON_Delete(data);
}

static void iptv_handle(target_t *target)
{
    const char *method = target->recvmsg->h.method;
    cJSON *data, *body;
    char *uri;

    if (!target->id) {
        if (strcmp(method, OGS_SBI_HTTP_METHOD_GET))
            ogs_assert(true == ogs_sbi_server_send_method_not_allowed(target->stream, target->recvmsg, "GET"));
        else
            iptv_get_all(target);
        return;
    }
    if (strcmp(method, OGS_SBI_HTTP_METHOD_PUT) && strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) && strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        ogs_assert(true == ogs_sbi_server_send_method_not_allowed(target->stream, target->recvmsg, "PUT, PATCH, DELETE"));
        return;
    }
    if (!document_get(OGS_DBI_IPTV_CONFIGURATIONS, target->id, &data)) {
        send_database_failure(target);
        return;
    }
    if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT)) {
        body = parse_body(target);
        if (body)
            iptv_store(target, data, body);
    } else if (!data) {
        send_not_found(target, "DATA_NOT_FOUND");
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        body = parse_body(target);
        if (body) {
            /* IptvConfigDataPatch has only this member */
            cJSON *patch = cJSON_CreateObject(), *patched = cJSON_Duplicate(data, 1);

            ogs_assert(patch && patched);
            if (ogs_sbi_json_get(body, "multiAccCtrls"))
                cJSON_AddItemToObject(patch, "multiAccCtrls", cJSON_DetachItemFromObjectCaseSensitive(body, "multiAccCtrls"));
            ogs_sbi_json_merge_patch(patched, patch);
            cJSON_Delete(patch);
            cJSON_Delete(body);
            iptv_store(target, data, patched);
        }
    } else if (document_delete(OGS_DBI_IPTV_CONFIGURATIONS, target->id) == OGS_DBI_FAILED) {
        send_database_failure(target);
    } else {
        uri = resource_uri(target, OGS_SBI_RESOURCE_NAME_IPTV_CONFIG_DATA, target->id);
        send_body(target, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
        iptv_changed(uri, data, NULL);
        ogs_free(uri);
    }
    cJSON_Delete(data);
}

/* === Subscriptions (TS 29.519 V19.9.0 clauses 6.2.13 and 6.2.14) === */

/* Each array of the filter of the query has a value in common with the same one of the entry, that can have more members */
static bool filter_matches(const cJSON *entry, const cJSON *wanted)
{
    const cJSON *member = NULL, *item = NULL;

    cJSON_ArrayForEach(member, wanted) {
        const cJSON *other = ogs_sbi_json_get(entry, member->string);
        bool found = other && !cJSON_IsArray(member) && ogs_sbi_json_is_equal(member, other);

        if (cJSON_IsArray(member) && cJSON_IsArray(other))
            cJSON_ArrayForEach(item, member)
                found = found || (cJSON_IsString(item) ? has_string(other, item->valuestring) : has_snssai(other, item));
        if (!found)
            return false;
    }
    return true;
}

static void subscription_get_all(target_t *target)
{
    const char *text = ogs_sbi_header_get(target->request->http.params, "data-filter");
    cJSON *wanted = text ? cJSON_Parse(text) : NULL, *documents, *body;
    const cJSON *document = NULL, *entry = NULL;

    if (text && !cJSON_IsObject(wanted)) {
        send_error(target, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "OPTIONAL_QUERY_PARAM_INCORRECT", "data-filter is not a DataFilter");
        cJSON_Delete(wanted);
        return;
    }
    documents = documents_find(OGS_DBI_APPLICATION_DATA_SUBSCRIPTIONS, cJSON_CreateObject());
    if (!documents) {
        send_database_failure(target);
        cJSON_Delete(wanted);
        return;
    }
    body = cJSON_CreateArray();
    ogs_assert(body);
    cJSON_ArrayForEach(document, documents) {
        const cJSON *subscription = ogs_sbi_json_get(document, "data");
        bool matches = !wanted;

        cJSON_ArrayForEach(entry, ogs_sbi_json_get(subscription, "dataFilters"))
            matches = matches || filter_matches(entry, wanted);
        if (matches && !has_expired(subscription))
            cJSON_AddItemToArray(body, cJSON_Duplicate(subscription, 1));
    }
    send_body(target, OGS_SBI_HTTP_STATUS_OK, NULL, body);
    cJSON_Delete(body);
    cJSON_Delete(documents);
    cJSON_Delete(wanted);
}

/* TS 29.519 V19.9.0 clauses 6.4.2.10 and 6.4.2.12: why it is not a valid ApplicationDataSubs, NULL if it is */
static const char *invalid_subscription(const cJSON *data)
{
    static const char *const arrays[] = { "dnns", "snssais", "internalGroupIds", "supis", "appIds" };
    const char *uri = ogs_sbi_json_get_string(data, "notificationUri");
    const cJSON *expiry = ogs_sbi_json_get(data, "expiry"), *correlation = ogs_sbi_json_get(data, "notifId");
    const cJSON *filters = ogs_sbi_json_get(data, "dataFilters"), *filter = NULL;
    ogs_time_t time;
    int i;

    if (!uri || (strncmp(uri, "http://", 7) && strncmp(uri, "https://", 8)))
        return "The notificationUri is not valid";
    if ((expiry && (!cJSON_IsString(expiry) || !ogs_sbi_time_from_string(&time, expiry->valuestring))) ||
        (correlation && !cJSON_IsString(correlation)))
        return "The expiry or the notifId is not valid";
    if (filters && (!cJSON_IsArray(filters) || !cJSON_GetArraySize(filters)))
        return "dataFilters is not valid";
    cJSON_ArrayForEach(filter, filters) {
        if (!is_name(ogs_sbi_json_get(filter, "dataInd")))
            return "A filter has no dataInd";
        for (i = 0; i < (int)OGS_ARRAY_SIZE(arrays); i++) {
            const cJSON *array = ogs_sbi_json_get(filter, arrays[i]);

            if (array && (!cJSON_IsArray(array) || !cJSON_GetArraySize(array)))
                return "An array of a filter is not valid";
        }
    }
    return can_be_kept(data) ? NULL : "A name cannot be stored";
}

/* Store a subscription; the data is deleted. A notifId is kept, and sent, only for the consumers that support it. */
static void subscription_store(target_t *target, cJSON *data, bool is_new)
{
    const char *features = ogs_sbi_json_get_string(data, "supportedFeatures"), *problem;
    uint64_t low = 0, high = 0;
    char *uri = NULL, *text;

    if (features)
        ogs_sbi_features_from_string(features, &low, &high);
    if (OGS_SBI_FEATURES_HI_IS_SET(high, OGS_SBI_NUDR_DR_NOTIF_CORRE_IDS_SUPPORT)) {
        low = high = 0;
        OGS_SBI_FEATURES_HI_SET(high, OGS_SBI_NUDR_DR_NOTIF_CORRE_IDS_SUPPORT);
    } else {
        low = high = 0;
        cJSON_DeleteItemFromObjectCaseSensitive(data, "notifId");
    }
    if (features) {
        text = ogs_sbi_features_to_string(low, high);
        ogs_assert(text);
        ogs_sbi_json_set(data, "supportedFeatures", cJSON_CreateString(text));
        ogs_free(text);
    }
    problem = invalid_subscription(data);
    if (problem) {
        send_error(target, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MSG_FORMAT", problem);
    } else if (!document_put(OGS_DBI_APPLICATION_DATA_SUBSCRIPTIONS, target->id, data, is_new)) {
        send_database_failure(target);
    } else {
        if (is_new)
            uri = resource_uri(target, OGS_SBI_RESOURCE_NAME_SUBS_TO_NOTIFY, target->id);
        send_body(target, is_new ? OGS_SBI_HTTP_STATUS_CREATED : OGS_SBI_HTTP_STATUS_OK, uri, data);
        if (uri)
            ogs_free(uri);
    }
    cJSON_Delete(data);
}

static void subscription_handle(target_t *target)
{
    const char *method = target->recvmsg->h.method;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];
    ogs_uuid_t uuid;
    cJSON *data, *body;

    if (!target->id) {
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
            subscription_get_all(target);
        } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
            body = parse_body(target);
            if (body) {
                ogs_uuid_get(&uuid);
                ogs_uuid_format(id, &uuid);
                target->id = id;
                subscription_store(target, body, true);
            }
        } else {
            ogs_assert(true == ogs_sbi_server_send_method_not_allowed(target->stream, target->recvmsg, "GET, POST"));
        }
        return;
    }
    if (strcmp(method, OGS_SBI_HTTP_METHOD_GET) && strcmp(method, OGS_SBI_HTTP_METHOD_PUT) && strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        ogs_assert(true == ogs_sbi_server_send_method_not_allowed(target->stream, target->recvmsg, "GET, PUT, DELETE"));
        return;
    }
    if (!document_get(OGS_DBI_APPLICATION_DATA_SUBSCRIPTIONS, target->id, &data)) {
        send_database_failure(target);
        return;
    }
    if (data && has_expired(data)) {
        document_delete(OGS_DBI_APPLICATION_DATA_SUBSCRIPTIONS, target->id);
        cJSON_Delete(data);
        data = NULL;
    }
    if (!data) {
        send_not_found(target, "SUBSCRIPTION_NOT_FOUND");
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
        send_body(target, OGS_SBI_HTTP_STATUS_OK, NULL, data);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT)) {
        body = parse_body(target);
        if (body)
            subscription_store(target, body, false);
    } else if (document_delete(OGS_DBI_APPLICATION_DATA_SUBSCRIPTIONS, target->id) == OGS_DBI_FAILED) {
        send_database_failure(target);
    } else {
        send_body(target, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    }
    cJSON_Delete(data);
}
