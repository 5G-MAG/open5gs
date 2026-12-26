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

/*
 * The MBS sessions of the API of TS 29.522 clause 5.20, over Nmbsmf_MBSSession (TS 29.532)
 */

#include "mbs-session.h"
#include "area.h"
#include "mb-smf.h"
#include "mbs-tmgi.h"

const nef_cause_t nef_mbs_session_causes[] = {
    { "INVALID_MBS_SERVICE_INFO", "INVALID_MBS_SERVICE_INFO", 400 },
    { "FILTER_RESTRICTIONS_NOT_RESPECTED",
        "FILTER_RESTRICTIONS_NOT_OBSERVED", 400 },
    { "MBS_SERVICE_INFO_NOT_AUTHORIZED",
        "MBS_SERVICE_INFO_NOT_AUTHORIZED", 403 },
    { "MBS_SESSION_ALREADY_CREATED", "MBS_SESSION_ALREADY_CREATED", 403 },
    { "OVERLAPPING_MBS_SERVICE_AREA", "OVERLAPPING_MBS_SERVICE_AREA", 403 },
    { "UNKNOWN_TMGI", "UNKNOWN_TMGI", 404 },
    { "UNKNOWN_MBS_SESSION", "MBS_SESSION_CONTEXT_NOT_FOUND", 404 },
    { "UNKNOWN_MBS_SERVICE_AREA", "UNKNOWN_MBS_SERVICE_AREA", 404 },
    { NULL },
};

/* The ones that MbsSession has only in responses: TS 29.571 clause 5.9.4.6 */
static const char *const read_only[] = {
    "tmgi", "expirationTime", "areaSessionId", "ingressTunAddr",
    "redMbsServArea", "extRedMbsServArea", NULL
};
/* The ones that it has only in requests */
static const char *const write_only[] = {
    "tmgiAllocReq", "serviceType", "ingressTunAddrReq", "ssm",
    "mbsServiceArea", "extMbsServiceArea", "dnn", "snssai", "anyUeInd", NULL
};
/* The ones that TS 29.532 adds for the other consumers of the MB-SMF */
static const char *const not_for_the_af[] = {
    "mbsSecurityContext", "contactPcfInd", "areaSessionPolicyId", NULL
};

static const nef_route_t routes[] = {
    { OGS_SBI_HTTP_METHOD_POST, "mbs-sessions", nef_handle_mbs_session_create,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_mbs_session_create_req },
    { OGS_SBI_HTTP_METHOD_GET, "mbs-sessions/subscriptions",
        nef_handle_mbs_subsc_list,
        .type = NEF_RESOURCE_NONE },
    { OGS_SBI_HTTP_METHOD_POST, "mbs-sessions/subscriptions",
        nef_handle_mbs_subsc_create,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_mbs_session_subsc },
    { OGS_SBI_HTTP_METHOD_GET, "mbs-sessions/subscriptions/{}",
        nef_handle_get, .type = NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION },
    { OGS_SBI_HTTP_METHOD_DELETE, "mbs-sessions/subscriptions/{}",
        nef_handle_mbs_subsc_delete,
        .type = NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION },
    /* the URI that the AF makes with the one of the session: clause 4.4.29.3.2 */
    { OGS_SBI_HTTP_METHOD_GET, "mbs-sessions/{}/subscriptions/{}",
        nef_handle_get, .type = NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION },
    { OGS_SBI_HTTP_METHOD_DELETE, "mbs-sessions/{}/subscriptions/{}",
        nef_handle_mbs_subsc_delete,
        .type = NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION },
    { OGS_SBI_HTTP_METHOD_PATCH, "mbs-sessions/{}",
        nef_handle_mbs_session_update, .type = NEF_RESOURCE_MBS_SESSION,
        .content_type = OGS_SBI_CONTENT_PATCH_TYPE,
        .schema = &nef_schema_patch_items },
    { OGS_SBI_HTTP_METHOD_DELETE, "mbs-sessions/{}",
        nef_handle_mbs_session_delete, .type = NEF_RESOURCE_MBS_SESSION },
    { NULL },
};

const nef_api_t nef_api_mbs_session = {
    .name = "3gpp-mbs-session",
    .service_name = OpenAPI_service_name__3gpp_mbs_session,
    .version = "1.3.0",
    .features = 1 << (NEF_MBS_SESSION_5MBS2 - 1) |
        1 << (NEF_MBS_SESSION_REDUCED_AREA - 1),
    .routes = routes,
};

static void remove_attributes(cJSON *json, const char *const *names)
{
    for (; *names; names++)
        cJSON_DeleteItemFromObjectCaseSensitive(json, *names);
}

static const cJSON *get(const cJSON *json, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(json, name);
}

/*
 * What the MB-SMF receives: the area in tracking areas and cells. False, with the end of the transaction, if
 * the operator has none there.
 */
static bool translate_area(nef_txn_t *txn, cJSON *session)
{
    const cJSON *external = get(session, "extMbsServiceArea");
    cJSON *area = NULL;

    if (!external) return true;

    area = nef_area_from_external(external);
    if (!area) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                "MBS_SERVICE_AREA_NOT_SUPPORTED", NULL);
        return false;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(session, "extMbsServiceArea");
    nef_json_set(session, "mbsServiceArea", area);

    return true;
}

/* === Creation ============================================================= */

/*
 * The state has "session", the one for the MB-SMF, and "subscriptionRef".
 */

static void create_session(nef_txn_t *txn);
static void session_created(nef_txn_t *txn, nef_answer_t *answer);
static void remove_from_mb_smf(const char *session_uri);
static cJSON *session_for_the_af(
        const nef_txn_t *txn, const cJSON *requested, const cJSON *created);

void nef_handle_mbs_session_create(nef_txn_t *txn)
{
    cJSON *requested = cJSON_GetObjectItemCaseSensitive(
            txn->body, "mbsSession");
    cJSON *session = NULL;
    const cJSON *id = NULL;
    const nef_tmgi_t *tmgi = NULL;
    nef_mb_smf_criteria_t criteria;

    remove_attributes(requested, read_only);
    remove_attributes(requested, not_for_the_af);
    if (!OGS_SBI_FEATURES_IS_SET(txn->features, NEF_MBS_SESSION_5MBS2)) {
        cJSON_DeleteItemFromObjectCaseSensitive(
                requested, "associatedSessionId");
        cJSON_DeleteItemFromObjectCaseSensitive(requested, "nrRedCapUeInfo");
    }

    /*
     * TS 29.571 V19.8.0 table 5.9.4.6-1: “At least one of the mbsSessionId IE and tmgiAllocReq IE shall be present. Both may be present if the mbsSessionId IE does not contain a TMGI (i.e. if it only contains a SSM).”
     */
    id = get(requested, "mbsSessionId");
    if (!id && !nef_json_is_true(requested, "tmgiAllocReq")) {
        nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "MANDATORY_IE_MISSING", "/mbsSession/mbsSessionId",
                "or a request to allocate a TMGI is missing");
        return;
    }
    if (get(id, "tmgi") && nef_json_is_true(requested, "tmgiAllocReq")) {
        nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "OPTIONAL_IE_INCORRECT", "/mbsSession/tmgiAllocReq",
                "excludes a TMGI in mbsSessionId");
        return;
    }
    tmgi = nef_tmgi_find(get(id, "tmgi"));
    if (tmgi && strcmp(tmgi->af_id, nef_json_string(txn->body, "afId")) != 0) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL,
                "The TMGI was allocated to another AF");
        return;
    }

    session = cJSON_Duplicate(requested, true);
    ogs_assert(session);
    cJSON_AddItemToObject(txn->state, "session", session);
    if (!translate_area(txn, session))
        return;

    if (get(requested, "mbsSessionSubsc")) {
        char ref[OGS_UUID_FORMATTED_LENGTH + 1];

        nef_resource_new_ref(ref);
        cJSON_AddStringToObject(txn->state, "subscriptionRef", ref);
        nef_json_set(session, "mbsSessionSubsc", nef_mbs_subsc_to_upstream(
                    get(requested, "mbsSessionSubsc"), ref));
    }

    memset(&criteria, 0, sizeof(criteria));
    criteria.mbs_session_id = id;
    criteria.area = get(session, "mbsServiceArea");
    criteria.external_area = get(requested, "extMbsServiceArea");
    criteria.s_nssai = get(session, "snssai");
    criteria.dnn = nef_json_string(session, "dnn");
    nef_mb_smf_select(txn, &criteria, create_session);
}

static void create_session(nef_txn_t *txn)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_mbssession;
    request.method = OGS_SBI_HTTP_METHOD_POST;
    request.component[0] = "mbs-sessions";
    request.nf_instance_id = nef_mb_smf_id(txn);
    request.body = cJSON_CreateObject();
    cJSON_AddItemToObject(request.body, "mbsSession",
            cJSON_Duplicate(get(txn->state, "session"), true));
    nef_txn_send(txn, &request, session_created);
}

static void session_created(nef_txn_t *txn, nef_answer_t *answer)
{
    const cJSON *requested = get(txn->body, "mbsSession");
    const cJSON *created = get(answer->json, "mbsSession");
    const char *af_id = nef_json_string(txn->body, "afId");
    const char *subscription_ref =
        nef_json_string(txn->state, "subscriptionRef");
    const char *mb_smf_id = answer->nf_instance_id ?
        answer->nf_instance_id : nef_mb_smf_id(txn);
    nef_resource_t *resource = NULL, *subscription = NULL;
    cJSON *response = NULL, *session = NULL;
    char *location = NULL;

    if (!NEF_IS_SUCCESS(answer->status) || !created || !answer->location) {
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    resource = nef_resource_add(txn, NEF_RESOURCE_MBS_SESSION);
    if (!resource) {
        remove_from_mb_smf(answer->location);
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                "INSUFFICIENT_RESOURCES", NULL);
        return;
    }

    resource->af_id = ogs_strdup(af_id);
    resource->body = cJSON_Duplicate(requested, true);
    cJSON_AddStringToObject(resource->upstream, "session", answer->location);
    if (mb_smf_id)
        cJSON_AddStringToObject(resource->upstream, "mbSmfId", mb_smf_id);

    session = session_for_the_af(txn, requested, created);
    if (subscription_ref)
        subscription = nef_mbs_subsc_add(subscription_ref, af_id,
                get(requested, "mbsSessionSubsc"),
                get(created, "mbsSessionSubsc"),
                nef_json_string(get(created, "mbsSessionSubsc"),
                    "mbsSessionSubscUri"), resource);
    if (subscription) {
        cJSON *json = cJSON_Duplicate(
                get(subscription->body, "subscription"), true);
        char *uri = nef_resource_uri(txn->stream_id, txn->api->name,
                "mbs-sessions/subscriptions", subscription->ref);

        cJSON_AddStringToObject(json, "mbsSessionSubscUri", uri);
        cJSON_AddStringToObject(json, "subscriptionId", subscription->ref);
        nef_json_set(session, "mbsSessionSubsc", json);
        cJSON_AddStringToObject(
                resource->upstream, "subscriptionRef", subscription->ref);
        ogs_free(uri);
    }

    /* the identity that the session has at the end, also if the AF did not give it */
    if (get(session, "mbsSessionId"))
        nef_json_set(resource->body, "mbsSessionId",
                cJSON_Duplicate(get(session, "mbsSessionId"), true));
    if (get(session, "tmgi")) {
        cJSON *id = cJSON_GetObjectItemCaseSensitive(
                resource->body, "mbsSessionId");

        if (!id)
            id = cJSON_AddObjectToObject(resource->body, "mbsSessionId");
        nef_json_set(id, "tmgi",
                cJSON_Duplicate(get(session, "tmgi"), true));
        cJSON_DeleteItemFromObjectCaseSensitive(
                resource->body, "tmgiAllocReq");
        nef_tmgi_store(get(session, "tmgi"), af_id, mb_smf_id, NULL,
                nef_json_string(session, "expirationTime"));
    }
    if (get(session, "areaSessionId"))
        cJSON_AddItemToObject(resource->body, "areaSessionId",
                cJSON_Duplicate(get(session, "areaSessionId"), true));

    response = cJSON_CreateObject();
    cJSON_AddItemToObject(response, "mbsSession", session);
    if (get(answer->json, "eventList")) {
        cJSON *events = cJSON_Duplicate(get(answer->json, "eventList"), true);
        const cJSON *correlation_id = get(
                get(requested, "mbsSessionSubsc"), "notifyCorrelationId");

        cJSON_DeleteItemFromObjectCaseSensitive(events, "notifyCorrelationId");
        if (correlation_id)
            cJSON_AddItemToObject(events, "notifyCorrelationId",
                    cJSON_Duplicate(correlation_id, true));
        cJSON_AddItemToObject(response, "eventList", events);
    }
    nef_add_features(txn, response);

    location = nef_resource_uri(txn->stream_id,
            txn->api->name, "mbs-sessions", resource->ref);
    if (!nef_txn_respond(txn, OGS_SBI_HTTP_STATUS_CREATED, response, location)) {
        /* nobody knows its URI */
        ogs_warn("The AF left before its MBS session was created");
        remove_from_mb_smf(answer->location);
        if (subscription)
            nef_resource_remove(subscription);
        nef_resource_remove(resource);
    }
    ogs_free(location);
    nef_txn_remove(txn);
}

static void remove_from_mb_smf(const char *session_uri)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_mbssession;
    request.method = OGS_SBI_HTTP_METHOD_DELETE;
    request.uri = session_uri;
    nef_send_and_forget(&request);
}

/* The representation of the response: what the AF asked for, as the MB-SMF took it */
static cJSON *session_for_the_af(
        const nef_txn_t *txn, const cJSON *requested, const cJSON *created)
{
    cJSON *session = cJSON_Duplicate(requested, true);
    const cJSON *external = get(requested, "extMbsServiceArea");
    const cJSON *item = NULL;
    cJSON *reduced = NULL;

    ogs_assert(session);
    cJSON_ArrayForEach(item, created)
        nef_json_set(session, item->string, cJSON_Duplicate(item, true));
    remove_attributes(session, write_only);
    remove_attributes(session, not_for_the_af);
    cJSON_DeleteItemFromObjectCaseSensitive(session, "mbsSessionSubsc");

    reduced = cJSON_DetachItemFromObjectCaseSensitive(
            session, "redMbsServArea");
    if (reduced && !OGS_SBI_FEATURES_IS_SET(
                txn->features, NEF_MBS_SESSION_REDUCED_AREA)) {
        ogs_warn("The MB-SMF reduced the area, that the AF cannot be told");
        cJSON_Delete(reduced);
    } else if (reduced && external) {
        cJSON *places = nef_area_to_external(external, reduced);

        cJSON_Delete(reduced);
        if (places)
            cJSON_AddItemToObject(session, "extRedMbsServArea", places);
    } else if (reduced) {
        cJSON_AddItemToObject(session, "redMbsServArea", reduced);
    }

    return session;
}

/* === Update =============================================================== */

/*
 * The state has "body", the session of the AF with the modifications; "session", the one for the MB-SMF; "patch", the
 * items for the MB-SMF.
 */

static const char *not_modifiable(const nef_txn_t *txn, const char *path);
static void update_session(nef_txn_t *txn);
static void session_updated(nef_txn_t *txn, nef_answer_t *answer);
static void add_patch_item(cJSON *patch, const char *name,
        const cJSON *old, const cJSON *new);

void nef_handle_mbs_session_update(nef_txn_t *txn)
{
    static const char *const names[] = {
        "mbsServiceArea", "mbsServInfo", "activityStatus", "mbsFsaIdList"
    };
    const nef_resource_t *resource = txn->resource;
    cJSON *body = cJSON_Duplicate(resource->body, true);
    cJSON *session = NULL, *old = NULL, *patch = NULL;
    const cJSON *item = NULL;
    nef_schema_error_t error;
    char param[32];
    int i = 0;

    ogs_assert(body);
    cJSON_ArrayForEach(item, txn->body) {
        const char *path = nef_json_string(item, "path");
        const char *from = nef_json_string(item, "from");
        const char *op = nef_json_string(item, "op");
        const char *reason =
            !strcmp(op, "test") ? NULL : not_modifiable(txn, path);

        if (!reason && from && !strcmp(op, "move"))
            reason = not_modifiable(txn, from);
        ogs_snprintf(param, sizeof(param), "/%d", i++);

        if (reason && *reason) {
            cJSON_Delete(body);
            nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                    "MODIFICATION_NOT_ALLOWED", param, reason);
            return;
        }
        /* an attribute that the NEF does not know: TS 29.500 clause 5.2.7.2 */
        if (reason)
            continue;
        if (!nef_json_patch(&body, item)) {
            cJSON_Delete(body);
            nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    "MANDATORY_IE_INCORRECT", param,
                    "cannot be done in the MBS session");
            return;
        }
    }
    cJSON_AddItemToObject(txn->state, "body", body);

    /* the area may change from places to tracking areas, or the opposite */
    if (get(body, "extMbsServiceArea") && get(body, "mbsServiceArea"))
        cJSON_DeleteItemFromObjectCaseSensitive(body,
                get(resource->body, "extMbsServiceArea") ?
                    "extMbsServiceArea" : "mbsServiceArea");
    if (!nef_schema_check(&nef_schema_mbs_session, body, &error)) {
        nef_txn_fail_schema(txn, &error);
        return;
    }

    session = cJSON_Duplicate(body, true);
    cJSON_AddItemToObject(txn->state, "session", session);
    if (!translate_area(txn, session))
        return;

    old = cJSON_Duplicate(resource->body, true);
    if (get(old, "extMbsServiceArea")) {
        cJSON *area = nef_area_from_external(get(old, "extMbsServiceArea"));

        if (area)
            nef_json_set(old, "mbsServiceArea", area);
    }
    patch = cJSON_AddArrayToObject(txn->state, "patch");
    for (i = 0; i < OGS_ARRAY_SIZE(names); i++)
        add_patch_item(patch, names[i],
                get(old, names[i]), get(session, names[i]));
    cJSON_Delete(old);

    update_session(txn);
}

/*
 * NULL if it can be modified, an empty string if it is not an attribute of MbsSession, or else the reason.
 *
 * TS 29.522 V19.8.0 clause 4.4.29.3.3: “For a multicast or a broadcast MBS session, only the "mbsServiceArea" attribute, and/or the "mbsServInfo" attribute may be modified. For a multicast MBS session, the "activityStatus" attribute may also be modified. For a broadcast MBS session, the "mbsFsaIdList" attribute may also be modified.”
 */
static const char *not_modifiable(const nef_txn_t *txn, const char *path)
{
    const nef_attribute_t *attribute = NULL;
    const char *type = nef_json_string(txn->resource->body, "serviceType");
    size_t len;
    int i;

    if (*path != '/')
        return "The path is not of an attribute";
    path++;
    len = strcspn(path, "/");

#define IS(name) (strlen(name) == len && !strncmp(path, name, len))
    if (IS("mbsServiceArea") || IS("extMbsServiceArea") || IS("mbsServInfo"))
        return NULL;
    if (IS("activityStatus"))
        return !strcmp(type, "MULTICAST") ? NULL :
            "Only a multicast MBS session has it";
    if (IS("mbsFsaIdList"))
        return !strcmp(type, "BROADCAST") ? NULL :
            "Only a broadcast MBS session has it";

    for (attribute = nef_schema_mbs_session.attributes;
            attribute->name; attribute++)
        if (IS(attribute->name))
            return "It is given only when the MBS session is created";
    for (i = 0; read_only[i]; i++)
        if (IS(read_only[i]))
            return "It is read only";
#undef IS

    return "";
}

static void add_patch_item(cJSON *patch, const char *name,
        const cJSON *old, const cJSON *new)
{
    cJSON *item = NULL;
    char path[64];

    if ((!old && !new) || (old && new && cJSON_Compare(old, new, true)))
        return;

    item = cJSON_CreateObject();
    ogs_snprintf(path, sizeof(path), "/%s", name);
    cJSON_AddStringToObject(item, "op",
            !new ? "remove" : old ? "replace" : "add");
    cJSON_AddStringToObject(item, "path", path);
    if (new)
        cJSON_AddItemToObject(item, "value", cJSON_Duplicate(new, true));
    cJSON_AddItemToArray(patch, item);
}

static void update_session(nef_txn_t *txn)
{
    const cJSON *patch = get(txn->state, "patch");
    nef_request_t request;

    if (!cJSON_GetArraySize(patch)) {
        nef_answer_t done = { .status = OGS_SBI_HTTP_STATUS_NO_CONTENT };

        session_updated(txn, &done);
        return;
    }

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_mbssession;
    request.method = OGS_SBI_HTTP_METHOD_PATCH;
    request.uri = nef_resource_upstream(txn->resource, "session");
    request.content_type = OGS_SBI_CONTENT_PATCH_TYPE;
    request.body = cJSON_Duplicate(patch, true);
    nef_txn_send(txn, &request, session_updated);
}

static void session_updated(nef_txn_t *txn, nef_answer_t *answer)
{
    nef_resource_t *resource = txn->resource;
    const cJSON *reduced = NULL, *external = NULL;
    cJSON *response = NULL, *body = NULL, *places = NULL;

    if (!NEF_IS_SUCCESS(answer->status)) {
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    body = cJSON_DetachItemFromObjectCaseSensitive(txn->state, "body");
    cJSON_Delete(resource->body);
    resource->body = body;

    reduced = get(get(answer->json, "mbsSession"), "redMbsServArea");
    if (reduced && OGS_SBI_FEATURES_IS_SET(
                txn->features, NEF_MBS_SESSION_REDUCED_AREA)) {
        external = get(body, "extMbsServiceArea");
        places = external ? nef_area_to_external(external, reduced) : NULL;
        response = cJSON_CreateObject();
        if (places)
            cJSON_AddItemToObject(response, "reducedExtMbsServArea", places);
        else if (!external)
            cJSON_AddItemToObject(response, "reducedMbsServArea",
                    cJSON_Duplicate(reduced, true));
        nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_OK, response);
        return;
    }

    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
}

/* === Deletion ============================================================= */

static void session_deleted(nef_txn_t *txn, nef_answer_t *answer);
static void remove_session(nef_resource_t *resource);

void nef_handle_mbs_session_delete(nef_txn_t *txn)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_mbssession;
    request.method = OGS_SBI_HTTP_METHOD_DELETE;
    request.uri = nef_resource_upstream(txn->resource, "session");
    nef_txn_send(txn, &request, session_deleted);
}

static void session_deleted(nef_txn_t *txn, nef_answer_t *answer)
{
    if (!NEF_IS_SUCCESS(answer->status) &&
        answer->status != OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    remove_session(txn->resource);
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
}

/* With the subscription that was created with it */
static void remove_session(nef_resource_t *resource)
{
    const char *ref = nef_resource_upstream(resource, "subscriptionRef");
    nef_resource_t *subscription = ref ? nef_resource_find(
            NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION, ref) : NULL;

    if (subscription)
        nef_resource_remove(subscription);
    nef_resource_remove(resource);
}

/* === Release by the MB-SMF ================================================ */

nef_resource_t *nef_mbs_session_find(
        const cJSON *mbs_session_id, const cJSON *area_session_id)
{
    const cJSON *tmgi = get(mbs_session_id, "tmgi");
    nef_resource_t *resource = NULL;

    for (resource = nef_resource_first(NEF_RESOURCE_MBS_SESSION); resource;
            resource = nef_resource_next(resource)) {
        const cJSON *id = get(resource->body, "mbsSessionId");

        if (area_session_id && !cJSON_Compare(area_session_id,
                    get(resource->body, "areaSessionId"), true))
            continue;
        if (tmgi ? nef_tmgi_is_equal(tmgi, get(id, "tmgi")) :
                cJSON_Compare(get(mbs_session_id, "ssm"),
                    get(id, "ssm"), true))
            return resource;
    }

    return NULL;
}

static void release_session(nef_txn_t *txn)
{
    remove_session(txn->resource);
    nef_txn_remove(txn);
}

void nef_mbs_session_released(nef_resource_t *resource)
{
    nef_resource_start(resource, release_session);
}
