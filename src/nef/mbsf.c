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

#include "mbsf.h"
#include "area.h"
#include "notify.h"

/* One kind of resource of the MBSF */
typedef struct kind_s {
    OpenAPI_service_name_e service_name;
    const char *collection;         /* the same one in both APIs */

    /* Attributes only of the responses, that a request cannot change */
    const char *const *read_only;

    /*
     * The representation of the AF as the MBSF receives it. NULL, with the
     * end of the transaction, if it cannot be.
     */
    cJSON *(*to_mbsf)(nef_txn_t *txn, const cJSON *body);
    /* What the MBSF has, for the AF that knows it as body; json is changed. */
    void (*to_af)(cJSON *json, const cJSON *body);
    /* The merge patch from one representation of the MBSF to another one */
    cJSON *(*patch)(const cJSON *from, const cJSON *to);
} kind_t;

static const kind_t *kind_of(const nef_txn_t *txn);

static const cJSON *get(const cJSON *json, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(json, name);
}

static void remove_attribute(cJSON *json, const char *name)
{
    cJSON_DeleteItemFromObjectCaseSensitive(json, name);
}

static void send_to_mbsf(nef_txn_t *txn, const char *method,
        cJSON *body, const char *content_type, nef_next_f next)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = kind_of(txn)->service_name;
    request.method = method;
    request.body = body;
    request.content_type = content_type;
    if (txn->resource) {
        request.uri = nef_resource_upstream(txn->resource, "uri");
    } else {
        request.component[0] = kind_of(txn)->collection;
        request.nf_instance_id = nef_json_string(txn->state, "mbsfId");
    }
    nef_txn_send(txn, &request, next);
}

/* === Failures of the MBSF ================================================= */

static const nef_cause_t ingest_causes[] = {
    { "INVALID_MBS_SERVICE_INFO", "INVALID_MBS_SERVICE_INFO", 400 },
    { "MBS_SERVICE_AREA_NOT_SUPPORTED", "MBS_SERVICE_AREA_NOT_SUPPORTED", 403 },
    { "MBS_SERVICE_INFO_NOT_AUTHORIZED",
        "MBS_SERVICE_INFO_NOT_AUTHORIZED", 403 },
    { "MBS_DIST_SESSION_ALREADY_CREATED",
        "MBS_DIST_SESSION_ALREADY_CREATED", 403 },
    { "OVERLAPPING_MBS_SERVICE_AREA", "OVERLAPPING_MBS_SERVICE_AREA", 403 },
    { "UNKNOWN_MBS_SERVICE_AREA", "UNKNOWN_MBS_SERVICE_AREA", 404 },
    { NULL },
};

static void reduced_area_to_af(cJSON *json, const cJSON *session);

/* The AF of a session with MBSErrorHandling is told what failed in each one. */
static void fail(
        nef_txn_t *txn, const nef_answer_t *answer, const cJSON *body)
{
    const cJSON *item = NULL, *sessions = get(body, "mbsDisSessInfos");
    cJSON *problem = NULL, *causes = NULL;
    int status;

    if (txn->route->type != NEF_RESOURCE_INGEST_SESSION ||
        !OGS_SBI_FEATURES_IS_SET(txn->features, NEF_INGEST_ERROR_HANDLING)) {
        nef_txn_relay_failure(txn, answer, NULL);
        return;
    }

    status = nef_failure_from_answer(answer, ingest_causes, &problem);
    if (cJSON_IsObject(get(answer->json, "causes"))) {
        causes = cJSON_Duplicate(get(answer->json, "causes"), true);
        cJSON_ArrayForEach(item, causes)
            reduced_area_to_af(cJSON_GetObjectItemCaseSensitive(
                        item, "redMbsServArea"), get(sessions, item->string));
        cJSON_AddItemToObject(problem, "causes", causes);
    }
    nef_txn_respond_problem(txn, status, problem);
    nef_txn_remove(txn);
}

/* === Creation ============================================================= */

static void created(nef_txn_t *txn, nef_answer_t *answer);

/* The part of the body that is not only of the responses */
static void remove_read_only(nef_txn_t *txn)
{
    const char *const *name = kind_of(txn)->read_only;

    for (; name && *name; name++)
        remove_attribute(txn->body, *name);
}

static void handle_create(nef_txn_t *txn)
{
    cJSON *body = NULL;
    char ref[OGS_UUID_FORMATTED_LENGTH + 1];

    nef_resource_new_ref(ref);
    cJSON_AddStringToObject(txn->state, "ref", ref);

    remove_read_only(txn);
    body = kind_of(txn)->to_mbsf(txn, txn->body);
    if (body)
        send_to_mbsf(txn, OGS_SBI_HTTP_METHOD_POST, body, NULL, created);
}

/* The features that the MBSF supports too */
static void negotiate(nef_txn_t *txn, const cJSON *json)
{
    static const struct {
        int af, mbsf;
    } map[] = {
        { NEF_INGEST_5MBS2, 1 },
        { NEF_INGEST_ERROR_HANDLING, 3 },
        { NEF_INGEST_PATCH_ENH, 4 },
    };
    const char *features = nef_json_string(json, "suppFeat");
    uint64_t supported = features ? strtoull(features, NULL, 16) : 0;
    int i;

    if (txn->route->type != NEF_RESOURCE_INGEST_SESSION)
        return;
    for (i = 0; i < OGS_ARRAY_SIZE(map); i++)
        if (!OGS_SBI_FEATURES_IS_SET(supported, map[i].mbsf))
            txn->features &= ~(UINT64_C(1) << (map[i].af - 1));
}

/*
 * What the resource is for the AF, from what the MBSF answers. body is what the AF asked for.
 */
static void set_body(nef_txn_t *txn, nef_resource_t *resource,
        const cJSON *json, const cJSON *body)
{
    cJSON *copy = NULL;

    if (cJSON_IsObject(json)) {
        copy = cJSON_Duplicate(json, true);
        ogs_assert(copy);
        kind_of(txn)->to_af(copy, body);
    } else {
        copy = cJSON_Duplicate(body, true);
        ogs_assert(copy);
    }
    remove_attribute(copy, "suppFeat");
    nef_add_features(txn, copy);

    cJSON_Delete(resource->body);
    resource->body = copy;
}

static void created(nef_txn_t *txn, nef_answer_t *answer)
{
    const char *collection = kind_of(txn)->collection;
    const char *id = NULL, *notif_uri = nef_json_string(txn->body, "notifUri");
    nef_resource_t *resource = NULL;
    nef_request_t request;
    char *location = NULL;

    if (!NEF_IS_SUCCESS(answer->status) || !answer->location) {
        fail(txn, answer, txn->body);
        return;
    }

    memset(&request, 0, sizeof(request));
    request.service_name = kind_of(txn)->service_name;
    request.method = OGS_SBI_HTTP_METHOD_DELETE;
    request.uri = answer->location;

    resource = nef_resource_add_free(
            txn->route->type, nef_json_string(txn->state, "ref"));
    if (!resource) {
        nef_send_and_forget(&request);
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                "INSUFFICIENT_RESOURCES", NULL);
        return;
    }

    negotiate(txn, answer->json);
    resource->has_features = txn->has_features;
    resource->features = txn->features;
    if (txn->client_id)
        resource->client_id = ogs_strdup(txn->client_id);
    set_body(txn, resource, answer->json, txn->body);

    id = strrchr(answer->location, '/');
    cJSON_AddStringToObject(resource->upstream, "uri", answer->location);
    cJSON_AddStringToObject(resource->upstream, "id",
            id ? id + 1 : answer->location);
    if (answer->nf_instance_id)
        cJSON_AddStringToObject(
                resource->upstream, "mbsfId", answer->nf_instance_id);
    if (notif_uri)
        cJSON_AddStringToObject(resource->upstream, "notifUri", notif_uri);

    location = nef_resource_uri(
            txn->stream_id, txn->api->name, collection, resource->ref);
    if (!nef_txn_respond(txn, OGS_SBI_HTTP_STATUS_CREATED,
                cJSON_Duplicate(resource->body, true), location)) {
        ogs_warn("The AF left before its resource was created");
        nef_send_and_forget(&request);
        nef_resource_remove(resource);
    }
    ogs_free(location);
    nef_txn_remove(txn);
}

/* === Reading, update and deletion ========================================= */

static void retrieved(nef_txn_t *txn, nef_answer_t *answer)
{
    nef_resource_t *resource = txn->resource;
    cJSON *body = NULL;

    if (answer->status != OGS_SBI_HTTP_STATUS_OK ||
        !cJSON_IsObject(answer->json)) {
        fail(txn, answer, resource->body);
        return;
    }

    body = cJSON_Duplicate(resource->body, true);
    set_body(txn, resource, answer->json, body);
    cJSON_Delete(body);
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_OK,
            cJSON_Duplicate(resource->body, true));
}

static void handle_retrieve(nef_txn_t *txn)
{
    send_to_mbsf(txn, OGS_SBI_HTTP_METHOD_GET, NULL, NULL, retrieved);
}

static void handle_list(nef_txn_t *txn)
{
    nef_respond_collection(txn, txn->route->type);
}

/* The state has "body", the representation that the AF wants. */
static void updated(nef_txn_t *txn, nef_answer_t *answer)
{
    nef_resource_t *resource = txn->resource;
    const cJSON *body = get(txn->state, "body");
    const char *notif_uri = nef_json_string(body, "notifUri");

    if (!NEF_IS_SUCCESS(answer->status)) {
        fail(txn, answer, body);
        return;
    }

    set_body(txn, resource, answer->json, body);
    if (notif_uri)
        nef_json_set_string(resource->upstream, "notifUri", notif_uri);

    if (cJSON_IsObject(answer->json))
        nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_OK,
                cJSON_Duplicate(resource->body, true));
    else
        nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
}

static void handle_replace(nef_txn_t *txn)
{
    cJSON *body = NULL;

    remove_read_only(txn);
    cJSON_AddItemToObject(
            txn->state, "body", cJSON_Duplicate(txn->body, true));
    body = kind_of(txn)->to_mbsf(txn, txn->body);
    if (body)
        send_to_mbsf(txn, OGS_SBI_HTTP_METHOD_PUT, body, NULL, updated);
}

/* The schema of the whole representation, that the route of PUT has */
static const nef_schema_t *whole_schema(const nef_txn_t *txn)
{
    const nef_route_t *route = NULL;

    for (route = txn->api->routes; route->method; route++)
        if (route->type == txn->route->type &&
            !strcmp(route->method, OGS_SBI_HTTP_METHOD_PUT))
            return route->schema;

    ogs_assert_if_reached();
    return NULL;
}

static void handle_modify(nef_txn_t *txn)
{
    const nef_attribute_t *attribute = NULL;
    nef_resource_t *resource = txn->resource;
    cJSON *patch = cJSON_CreateObject();
    cJSON *body = NULL, *from = NULL, *to = NULL, *item = NULL;
    nef_schema_error_t error;

    ogs_assert(patch);
    remove_read_only(txn);
    /* the attributes that the type of the patch does not have are ignored */
    for (attribute = txn->route->schema->attributes;
            attribute->name; attribute++) {
        item = cJSON_DetachItemFromObjectCaseSensitive(
                txn->body, attribute->name);
        if (item)
            cJSON_AddItemToObject(patch, attribute->name, item);
    }

    if (txn->route->type == NEF_RESOURCE_INGEST_SESSION &&
        !OGS_SBI_FEATURES_IS_SET(txn->features, NEF_INGEST_PATCH_ENH)) {
        cJSON_ArrayForEach(item, get(patch, "mbsDisSessInfos")) {
            if (cJSON_IsNull(item)) {
                cJSON_Delete(patch);
                nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        "OPTIONAL_IE_INCORRECT", "/mbsDisSessInfos",
                        "is null without the feature MBSPatchEnh");
                return;
            }
        }
    }

    body = nef_json_merge(cJSON_Duplicate(resource->body, true), patch);
    cJSON_Delete(patch);
    cJSON_AddItemToObject(txn->state, "body", body);
    if (!nef_schema_check(whole_schema(txn), body, &error)) {
        nef_txn_fail_schema(txn, &error);
        return;
    }

    to = kind_of(txn)->to_mbsf(txn, body);
    if (!to)
        return;
    from = kind_of(txn)->to_mbsf(txn, resource->body);
    if (!from) {
        cJSON_Delete(to);
        return;
    }
    patch = kind_of(txn)->patch(from, to);
    cJSON_Delete(from);
    cJSON_Delete(to);

    /* a new URI of the AF, for example, is not known by the MBSF */
    if (!patch->child) {
        nef_answer_t done = { .status = OGS_SBI_HTTP_STATUS_NO_CONTENT };

        cJSON_Delete(patch);
        updated(txn, &done);
        return;
    }
    send_to_mbsf(txn, OGS_SBI_HTTP_METHOD_PATCH,
            patch, OGS_SBI_CONTENT_MERGE_PATCH_TYPE, updated);
}

static void deleted(nef_txn_t *txn, nef_answer_t *answer)
{
    /* what is not there is deleted */
    if (!NEF_IS_SUCCESS(answer->status) &&
        answer->status != OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        fail(txn, answer, txn->resource->body);
        return;
    }

    nef_resource_remove(txn->resource);
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
}

static void handle_delete(nef_txn_t *txn)
{
    send_to_mbsf(txn, OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL, deleted);
}

/*
 * A merge patch with whole attributes, because the types of the patches have the mandatory attributes of the
 * whole ones
 */
static cJSON *patch_of_attributes(const cJSON *from, const cJSON *to)
{
    cJSON *patch = cJSON_CreateObject();
    const cJSON *item = NULL, *old = NULL, *member = NULL;

    ogs_assert(patch);
    cJSON_ArrayForEach(item, to) {
        cJSON *copy = NULL;

        old = get(from, item->string);
        if (old && ogs_sbi_json_is_equal(old, item))
            continue;
        copy = cJSON_Duplicate(item, true);
        ogs_assert(copy);
        if (cJSON_IsObject(item))
            cJSON_ArrayForEach(member, old)
                if (!get(item, member->string))
                    cJSON_AddNullToObject(copy, member->string);
        cJSON_AddItemToObject(patch, item->string, copy);
    }
    cJSON_ArrayForEach(item, from)
        if (!get(to, item->string))
            cJSON_AddNullToObject(patch, item->string);

    return patch;
}

/* === MBS User Services ==================================================== */

static cJSON *user_service_to_mbsf(nef_txn_t *txn, const cJSON *body)
{
    cJSON *json = cJSON_Duplicate(body, true);

    ogs_assert(json);
    /* the API has no features: TS 29.522 table 5.26.6-1 */
    remove_attribute(json, "suppFeat");

    return json;
}

static void user_service_to_af(cJSON *json, const cJSON *body)
{
    /* the same in both sides */
}

static const kind_t user_service = {
    .service_name = OpenAPI_service_name_nmbsf_mbs_us,
    .collection = "mbs-user-services",
    .to_mbsf = user_service_to_mbsf,
    .to_af = user_service_to_af,
    .patch = patch_of_attributes,
};

/* === MBS User Data Ingest Sessions ======================================== */

static const char *const ingest_read_only[] = {
    "mbsUserServAnmt", "mbsUserServiceAnmt", "mbsUserServiceAnmtUrl",
    "failedDistSessions", "redMbsServAreaInfo", NULL
};

static bool distribution_session_to_mbsf(nef_txn_t *txn,
        cJSON *session, const char *key, bool is_broadcast);

/*
 * [Implementation-defined] Jaime (UPV): an MBS User Service that the NEF does not have is a wrong value of
 * mbsUserServId, because TS 29.522 has no error for it.
 */
static cJSON *ingest_session_to_mbsf(nef_txn_t *txn, const cJSON *body)
{
    const nef_resource_t *service = nef_resource_find(
            NEF_RESOURCE_MBS_USER_SERVICE,
            nef_json_string(body, "mbsUserServId"));
    cJSON *json = NULL, *session = NULL;
    const char *service_type = NULL;
    uint64_t features = 0;
    int i;

    if (!service) {
        nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "MANDATORY_IE_INCORRECT", "/mbsUserServId",
                "is not an MBS User Service");
        return NULL;
    }
    if (nef_resource_upstream(service, "mbsfId"))
        nef_json_set_string(txn->state, "mbsfId",
                nef_resource_upstream(service, "mbsfId"));

    json = cJSON_Duplicate(body, true);
    ogs_assert(json);
    nef_json_set_string(
            json, "mbsUserServId", nef_resource_upstream(service, "id"));
    for (i = 0; ingest_read_only[i]; i++)
        remove_attribute(json, ingest_read_only[i]);
    if (!OGS_SBI_FEATURES_IS_SET(txn->features, NEF_INGEST_5MBS2))
        remove_attribute(json, "actPeriodsRepRule");
    service_type = nef_json_string(service->body, "servType");
    cJSON_ArrayForEach(session,
            cJSON_GetObjectItemCaseSensitive(json, "mbsDisSessInfos")) {
        if (!distribution_session_to_mbsf(txn, session, session->string,
                    service_type && !strcmp(service_type, "BROADCAST"))) {
            cJSON_Delete(json);
            return NULL;
        }
    }

    /* the numbers of TS 29.580 clause 6.2.8 */
    if (OGS_SBI_FEATURES_IS_SET(txn->features, NEF_INGEST_5MBS2))
        features |= 1 << 0;
    if (OGS_SBI_FEATURES_IS_SET(txn->features, NEF_INGEST_ERROR_HANDLING))
        features |= 1 << 2;
    if (OGS_SBI_FEATURES_IS_SET(txn->features, NEF_INGEST_PATCH_ENH))
        features |= 1 << 3;
    remove_attribute(json, "suppFeat");
    if (txn->has_features)
        cJSON_AddItemToObject(
                json, "suppFeat", nef_features_to_json(features));

    return json;
}

/*
 * TS 29.580 V19.6.0 table 6.2.6.2.3-1: “This attribute may be present only over the Nmb10/Nmb5 interface and only provided by a trusted/internal AF (i.e. MBS Application Provider).”
 */
static bool distribution_session_to_mbsf(nef_txn_t *txn,
        cJSON *session, const char *key, bool is_broadcast)
{
    const cJSON *external = get(session, "extTgtServAreas");
    cJSON *area = NULL;
    char *param = NULL;

    remove_attribute(session, "mbsDistSessionId");
    remove_attribute(session, "mbsDistSessState");
    if (!OGS_SBI_FEATURES_IS_SET(txn->features, NEF_INGEST_5MBS2)) {
        remove_attribute(session, "associatedSessionId");
        remove_attribute(session, "nrRedCapUeInfo");
    }

    if (get(session, "tgtServAreas")) {
        param = ogs_msprintf("/mbsDisSessInfos/%s/tgtServAreas", key);
        ogs_assert(param);
        nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "OPTIONAL_IE_INCORRECT", param,
                "is only for a trusted AF: extTgtServAreas is used instead");
        ogs_free(param);
        return false;
    }
    if (!external) return true;

    /* TS 23.247 clause 6.21, NOTE 3: a location dependent one is not over NR NTN */
    area = is_broadcast && !nef_json_is_true(session, "locationDependent") ?
        nef_area_for_broadcast(external) : nef_area_from_external(external);
    if (!area) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                OGS_SBI_FEATURES_IS_SET(txn->features,
                    NEF_INGEST_ERROR_HANDLING) ?
                    "MBS_SERVICE_AREA_NOT_SUPPORTED" : NULL,
                "The operator has no area for the places");
        return false;
    }
    remove_attribute(session, "extTgtServAreas");
    cJSON_AddItemToObject(session, "tgtServAreas", area);

    return true;
}

/* A ReducedMbsServArea of the distribution session that the AF asked for */
static void reduced_area_to_af(cJSON *json, const cJSON *session)
{
    const cJSON *external = get(session, "extTgtServAreas");
    cJSON *area = NULL, *places = NULL;

    if (!json) return;

    area = cJSON_DetachItemFromObjectCaseSensitive(json, "reducedMbsServArea");
    if (area && external)
        places = nef_area_to_external(external, area);
    if (places)
        cJSON_AddItemToObject(json, "reducedExtMbsServArea", places);
    cJSON_Delete(area);
}

static void ingest_session_to_af(cJSON *json, const cJSON *body)
{
    const cJSON *requested = get(body, "mbsDisSessInfos");
    const cJSON *external = NULL;
    cJSON *item = NULL;

    nef_json_set(json, "mbsUserServId",
            cJSON_Duplicate(get(body, "mbsUserServId"), true));

    cJSON_ArrayForEach(item,
            cJSON_GetObjectItemCaseSensitive(json, "mbsDisSessInfos")) {
        remove_attribute(item, "tgtServAreas");
        external = get(get(requested, item->string), "extTgtServAreas");
        if (external)
            nef_json_set(item, "extTgtServAreas",
                    cJSON_Duplicate(external, true));
    }
    cJSON_ArrayForEach(item,
            cJSON_GetObjectItemCaseSensitive(json, "redMbsServAreaInfo"))
        reduced_area_to_af(item, get(requested, item->string));
    cJSON_ArrayForEach(item, cJSON_GetObjectItemCaseSensitive(
                cJSON_GetObjectItemCaseSensitive(json, "failedDistSessions"),
                "causes"))
        reduced_area_to_af(cJSON_GetObjectItemCaseSensitive(
                    item, "redMbsServArea"), get(requested, item->string));
}

cJSON *nef_ingest_session_patch(const cJSON *from, const cJSON *to)
{
    static const char *const mandatory[] =
        { "distrMethod", "maxContBitRate" };
    const cJSON *old = get(from, "mbsDisSessInfos"), *item = NULL;
    const cJSON *new = get(to, "mbsDisSessInfos");
    cJSON *patch = patch_of_attributes(from, to);
    cJSON *sessions = NULL;
    int i;

    remove_attribute(patch, "mbsDisSessInfos");
    if (ogs_sbi_json_is_equal(old, new))
        return patch;

    sessions = cJSON_AddObjectToObject(patch, "mbsDisSessInfos");
    ogs_assert(sessions);
    cJSON_ArrayForEach(item, new) {
        cJSON *session = NULL;

        if (ogs_sbi_json_is_equal(get(old, item->string), item))
            continue;
        session = patch_of_attributes(get(old, item->string), item);
        for (i = 0; i < OGS_ARRAY_SIZE(mandatory); i++)
            nef_json_set(session, mandatory[i],
                    cJSON_Duplicate(get(item, mandatory[i]), true));
        cJSON_AddItemToObject(sessions, item->string, session);
    }
    cJSON_ArrayForEach(item, old)
        if (!get(new, item->string))
            cJSON_AddNullToObject(sessions, item->string);

    return patch;
}

static const kind_t ingest_session = {
    .service_name = OpenAPI_service_name_nmbsf_mbs_ud_ingest,
    .collection = "sessions",
    .read_only = ingest_read_only,
    .to_mbsf = ingest_session_to_mbsf,
    .to_af = ingest_session_to_af,
    .patch = nef_ingest_session_patch,
};

/* === Subscriptions to the status of the ingest sessions =================== */

static cJSON *subscription_to_mbsf(nef_txn_t *txn, const cJSON *body)
{
    const nef_resource_t *session = nef_resource_find(
            NEF_RESOURCE_INGEST_SESSION,
            nef_json_string(body, "mbsIngSessionId"));
    const char *ref = txn->resource ?
        txn->resource->ref : nef_json_string(txn->state, "ref");
    cJSON *json = NULL;
    char *uri = NULL;

    if (!session) {
        nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "MANDATORY_IE_INCORRECT", "/mbsIngSessionId",
                "is not an MBS User Data Ingest Session");
        return NULL;
    }
    if (nef_resource_upstream(session, "mbsfId"))
        nef_json_set_string(txn->state, "mbsfId",
                nef_resource_upstream(session, "mbsfId"));

    json = cJSON_Duplicate(body, true);
    ogs_assert(json);
    uri = nef_callback_uri(NEF_CALLBACK_INGEST_STATUS, ref);
    nef_json_set_string(
            json, "mbsIngSessionId", nef_resource_upstream(session, "id"));
    nef_json_set_string(json, "notifUri", uri);
    ogs_free(uri);

    return json;
}

static void subscription_to_af(cJSON *json, const cJSON *body)
{
    nef_json_set(json, "mbsIngSessionId",
            cJSON_Duplicate(get(body, "mbsIngSessionId"), true));
    nef_json_set(json, "notifUri",
            cJSON_Duplicate(get(body, "notifUri"), true));
}

static const kind_t ingest_subscription = {
    .service_name = OpenAPI_service_name_nmbsf_mbs_ud_ingest,
    .collection = "status-subscriptions",
    .to_mbsf = subscription_to_mbsf,
    .to_af = subscription_to_af,
    .patch = patch_of_attributes,
};

/*
 * TS 29.522 V19.8.0 clause 4.4.29.6.9: “Upon reception of an MBS User Data Ingest Session Status Notification from the MBSF, as specified in 3GPP TS 29.580 [66], the NEF shall relay this notification to the AF by sending a Nnef_MBSUserDataIngestSession_StatusNotify request message to the AF using the HTTP POST method and targeting the notification URI provided by the AF during the creation of the corresponding MBS User Data Ingest Session Status Subscription, with the request body including the MBSUserDataIngStatNotif data structure, as specified in clause 5.27.4.2.3.1.”
 */
void nef_handle_ingest_status(nef_txn_t *txn)
{
    const nef_resource_t *resource = txn->resource;
    cJSON *body = cJSON_Duplicate(txn->body, true);

    ogs_assert(body);
    nef_json_set(body, "mbsIngSessionId", cJSON_Duplicate(
                get(resource->body, "mbsIngSessionId"), true));
    nef_txn_respond(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    nef_notify(nef_resource_upstream(resource, "notifUri"), body);
    nef_txn_remove(txn);
}

/* === APIs ================================================================= */

static const kind_t *kind_of(const nef_txn_t *txn)
{
    switch (txn->route->type) {
    case NEF_RESOURCE_MBS_USER_SERVICE:
        return &user_service;
    case NEF_RESOURCE_INGEST_SESSION:
        return &ingest_session;
    default:
        ogs_assert(txn->route->type == NEF_RESOURCE_INGEST_SUBSCRIPTION);
        return &ingest_subscription;
    }
}

/* .type of the collections says which one it is */
#define COLLECTION(path, type_, schema_) \
    { OGS_SBI_HTTP_METHOD_GET, path, handle_list, .type = type_ }, \
    { OGS_SBI_HTTP_METHOD_POST, path, handle_create, .type = type_, \
        .content_type = OGS_SBI_CONTENT_JSON_TYPE, .schema = &schema_ }
#define INDIVIDUAL(path, type_, schema_, patch_schema) \
    { OGS_SBI_HTTP_METHOD_GET, path, handle_retrieve, .type = type_ }, \
    { OGS_SBI_HTTP_METHOD_PUT, path, handle_replace, .type = type_, \
        .content_type = OGS_SBI_CONTENT_JSON_TYPE, .schema = &schema_ }, \
    { OGS_SBI_HTTP_METHOD_PATCH, path, handle_modify, .type = type_, \
        .content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE, \
        .schema = &patch_schema }, \
    { OGS_SBI_HTTP_METHOD_DELETE, path, handle_delete, .type = type_ }

static const nef_route_t user_service_routes[] = {
    COLLECTION("mbs-user-services", NEF_RESOURCE_MBS_USER_SERVICE,
            nef_schema_user_service),
    INDIVIDUAL("mbs-user-services/{}", NEF_RESOURCE_MBS_USER_SERVICE,
            nef_schema_user_service, nef_schema_user_service_patch),
    { NULL },
};

const nef_api_t nef_api_mbs_user_service = {
    .name = "3gpp-mbs-us",
    .service_name = OpenAPI_service_name__3gpp_mb_us,
    .version = "1.1.0",
    .routes = user_service_routes,
};

static const nef_route_t ingest_routes[] = {
    COLLECTION("sessions", NEF_RESOURCE_INGEST_SESSION,
            nef_schema_ingest_session),
    INDIVIDUAL("sessions/{}", NEF_RESOURCE_INGEST_SESSION,
            nef_schema_ingest_session, nef_schema_ingest_session_patch),
    COLLECTION("status-subscriptions", NEF_RESOURCE_INGEST_SUBSCRIPTION,
            nef_schema_ingest_subscription),
    INDIVIDUAL("status-subscriptions/{}", NEF_RESOURCE_INGEST_SUBSCRIPTION,
            nef_schema_ingest_subscription,
            nef_schema_ingest_subscription_patch),
    { NULL },
};

const nef_api_t nef_api_mbs_ingest = {
    .name = "3gpp-mbs-ud-ingest",
    .service_name = OpenAPI_service_name__3gpp_mb_ud_ingest,
    .version = "1.2.2",
    .features = 1 << (NEF_INGEST_5MBS2 - 1) |
        1 << (NEF_INGEST_ERROR_HANDLING - 1) |
        1 << (NEF_INGEST_PATCH_ENH - 1),
    .routes = ingest_routes,
};
