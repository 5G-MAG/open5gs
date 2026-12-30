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

#include "group-msg.h"
#include "area.h"
#include "mbsf.h"
#include "notify.h"
#include "sbi-path.h"

/* From where the MBSTF pulls the files */
#define FILE_API_NAME "nef-mbs-object"
#define FILE_PATH "objects"
#define FILE_CONTENT_TYPE "application/octet-stream"

/* The only MBS Distribution Session of a delivery */
#define DISTRIBUTION_SESSION "1"

/*
 * [Implementation-defined] Jaime (UPV): a delivery whose end the MBSF does not notify is given up as failed this time
 * after the one that the AF asked for.
 */
#define END_MARGIN ogs_time_from_sec(60)

static const nef_cause_t causes[] = {
    { "MBS_SERVICE_AREA_NOT_SUPPORTED", "MBS_SERVICE_AREA_NOT_SUPPORTED", 403 },
    { NULL },
};

static const cJSON *get(const cJSON *json, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(json, name);
}

static void send_to_mbsf(nef_txn_t *txn, const char *method,
        OpenAPI_service_name_e service_name, const char *collection,
        cJSON *body, nef_next_f next)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = service_name;
    request.method = method;
    request.component[0] = collection;
    request.nf_instance_id = nef_resource_upstream(txn->resource, "mbsfId");
    request.body = body;
    nef_txn_send(txn, &request, next);
}

static void send_to_resource(nef_txn_t *txn, const char *method,
        OpenAPI_service_name_e service_name, const char *name,
        cJSON *body, nef_next_f next)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = service_name;
    request.method = method;
    request.uri = nef_resource_upstream(txn->resource, name);
    request.body = body;
    request.content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
    nef_txn_send(txn, &request, next);
}

static cJSON *service_area(const cJSON *body);

/* False, with the end of the transaction, if the times or the area are wrong */
static bool check_delivery(nef_txn_t *txn, const cJSON *body)
{
    ogs_time_t start, end;
    cJSON *area = NULL;

    if (!ogs_sbi_time_from_string(
                &start, (char *)nef_json_string(body, "startTime")) ||
        !ogs_sbi_time_from_string(
                &end, (char *)nef_json_string(body, "endTime")) ||
        end <= start || end <= ogs_time_now()) {
        nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "MANDATORY_IE_INCORRECT", "/endTime",
                "is not after startTime and the present time");
        return false;
    }

    area = service_area(body);
    if (!area) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                "MBS_SERVICE_AREA_NOT_SUPPORTED", NULL);
        return false;
    }
    cJSON_Delete(area);

    return true;
}

/* The area for the MBSF, NULL if the operator has none for the places */
static cJSON *service_area(const cJSON *body)
{
    const cJSON *area = get(body, "mbsServArea");

    return get(area, "geographicAreaList") || get(area, "civicAddressList") ?
        nef_area_for_broadcast(area) : cJSON_Duplicate(area, true);
}

/* The MBS User Data Ingest Session of a delivery */
static cJSON *ingest_session(
        const nef_resource_t *resource, const cJSON *body)
{
    cJSON *json = cJSON_CreateObject(), *area = service_area(body);
    cJSON *session = NULL, *item = NULL, *ids = NULL;

    ogs_assert(json && area);
    cJSON_AddStringToObject(json, "mbsUserServId",
            nef_resource_upstream(resource, "serviceId"));

    session = cJSON_AddObjectToObject(cJSON_AddObjectToObject(
                json, "mbsDisSessInfos"), DISTRIBUTION_SESSION);
    ogs_assert(session);
    cJSON_AddStringToObject(session, "distrMethod", "OBJECT");
    cJSON_AddStringToObject(session, "maxContBitRate",
            nef_self()->group_message.max_bit_rate);
    item = cJSON_AddObjectToObject(session, "objDistrInfo");
    ogs_assert(item);
    cJSON_AddStringToObject(item, "operatingMode", "SINGLE");
    ids = cJSON_AddArrayToObject(item, "objAcqIds");
    /*
     * TS 26.502 V19.6.0 clause 6.1: “When the push-based object acquisition method is provisioned, the set of Object acquisition identifiers shall be empty.”
     */
    if (nef_self()->group_message.is_push) {
        cJSON_AddStringToObject(item, "objAcqMethod", "PUSH");
    } else {
        cJSON_AddStringToObject(item, "objAcqMethod", "PULL");
        cJSON_AddItemToArray(ids, cJSON_CreateString(resource->ref));
        cJSON_AddStringToObject(item, "objIngUri",
                nef_resource_upstream(resource, "filesUri"));
    }
    cJSON_AddItemToObject(session, "tgtServAreas", area);
    if (get(body, "nrRedCapUeInfo"))
        cJSON_AddItemToObject(session, "nrRedCapUeInfo",
                cJSON_Duplicate(get(body, "nrRedCapUeInfo"), true));

    item = cJSON_CreateObject();
    ogs_assert(item);
    cJSON_AddStringToObject(
            item, "startTime", nef_json_string(body, "startTime"));
    cJSON_AddStringToObject(
            item, "stopTime", nef_json_string(body, "endTime"));
    cJSON_AddItemToArray(cJSON_AddArrayToObject(json, "actPeriods"), item);

    return json;
}

static void push_file(nef_resource_t *resource);
static void delivery_expired(ogs_pool_id_t id);

static void set_end(nef_resource_t *resource)
{
    ogs_time_t end;

    if (ogs_sbi_time_from_string(&end,
                (char *)nef_json_string(resource->body, "endTime")))
        nef_resource_set_expiry(
                resource, end + END_MARGIN, delivery_expired);
}

/* === Creation ============================================================= */

/*
 * TS 23.247 V19.3.0 clause 7.5.1: “The NEF performs Application Service Provisioning by invoking Nmbsf_MBSUserService_Create and Nmbsf_MBSUserDataIngestSession_Create towards the MBSF using Object Distribution Method as specified in TS 26.502 [18].”
 */

static cJSON *user_service(const char *ext_group_id);
static void service_created(nef_txn_t *txn, nef_answer_t *answer);
static void session_created(nef_txn_t *txn, nef_answer_t *answer);
static void subscribed(nef_txn_t *txn, nef_answer_t *answer);
static void announcement_asked(nef_txn_t *txn, nef_answer_t *answer);
static void fail_creation(nef_txn_t *txn, nef_answer_t *answer);
static void undo_creation(nef_resource_t *resource);
static void complete(nef_txn_t *txn);

static void handle_create(nef_txn_t *txn)
{
    nef_resource_t *resource = NULL;
    const char *af_id = nef_json_string(txn->body, "afId");
    char *uri = NULL;

    if (!check_delivery(txn, txn->body))
        return;

    resource = nef_resource_add(txn, NEF_RESOURCE_GROUP_MESSAGE);
    if (!resource) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                "INSUFFICIENT_RESOURCES", NULL);
        return;
    }
    if (af_id)
        resource->af_id = ogs_strdup(af_id);

    uri = nef_resource_uri(txn->stream_id, FILE_API_NAME, FILE_PATH, "");
    cJSON_AddStringToObject(resource->upstream, "filesUri", uri);
    cJSON_AddStringToObject(resource->upstream, "payload",
            nef_json_string(txn->body, "payload"));
    ogs_free(uri);

    send_to_mbsf(txn, OGS_SBI_HTTP_METHOD_POST,
            OpenAPI_service_name_nmbsf_mbs_us, "mbs-user-services",
            user_service(nef_json_string(txn->body, "extGroupId")),
            service_created);
}

/*
 * [Implementation-defined] Jaime (UPV): the UEs find the service by the group: its external identifier is a URI of the
 * scheme "acct" with the external group identifier, that is also its name.
 */
static cJSON *user_service(const char *ext_group_id)
{
    cJSON *json = cJSON_CreateObject(), *name = cJSON_CreateObject();
    char *uri = ogs_msprintf("acct:%s", ext_group_id);

    ogs_assert(json && name && uri);
    cJSON_AddItemToArray(cJSON_AddArrayToObject(json, "extServiceIds"),
            cJSON_CreateString(uri));
    cJSON_AddStringToObject(json, "servType", "BROADCAST");
    cJSON_AddStringToObject(
            json, "servClass", nef_self()->group_message.service_class);
    /* the AF announces the service: TS 23.247 clause 7.5.1, step 9 */
    cJSON_AddItemToArray(cJSON_AddArrayToObject(json, "servAnnModes"),
            cJSON_CreateString("PASSED_BACK"));
    cJSON_AddStringToObject(name, "language", "en");
    cJSON_AddStringToObject(name, "servName", ext_group_id);
    cJSON_AddItemToArray(cJSON_AddArrayToObject(json, "servNameDescs"), name);
    ogs_free(uri);

    return json;
}

static bool is_created(const nef_answer_t *answer)
{
    return NEF_IS_SUCCESS(answer->status) && answer->location;
}

static void service_created(nef_txn_t *txn, nef_answer_t *answer)
{
    nef_resource_t *resource = txn->resource;
    const char *id = NULL;
    cJSON *session = NULL;

    if (!is_created(answer)) {
        fail_creation(txn, answer);
        return;
    }

    id = strrchr(answer->location, '/');
    cJSON_AddStringToObject(resource->upstream, "service", answer->location);
    cJSON_AddStringToObject(resource->upstream, "serviceId",
            id ? id + 1 : answer->location);
    if (answer->nf_instance_id)
        cJSON_AddStringToObject(
                resource->upstream, "mbsfId", answer->nf_instance_id);

    session = ingest_session(resource, txn->body);
    /* 5MBS2 and MBSErrorHandling: TS 29.580 clause 6.2.8 */
    cJSON_AddStringToObject(session, "suppFeat", "5");
    send_to_mbsf(txn, OGS_SBI_HTTP_METHOD_POST,
            OpenAPI_service_name_nmbsf_mbs_ud_ingest, "sessions",
            session, session_created);
}

/*
 * The announcement that the MBSF has for the AF, if the answer brings it, the area that the MB-SMF retains if it is
 * smaller than the one asked for, and where the MBSTF expects the files that are pushed.
 * TS 29.580 V19.6.0 table 6.2.6.2.5-1: “When the "objAcqMethod" attribute is set to "PUSH", this attribute may be provided by the MBSF in the response to the creation and/or update/modification request of the corresponding MBS User Data Ingest Session.”
 */
static bool take_announcement(nef_txn_t *txn, const nef_answer_t *answer)
{
    const char *ingest_uri = nef_json_string(
            get(get(get(answer->json, "mbsDisSessInfos"),
                    DISTRIBUTION_SESSION), "objDistrInfo"), "objIngUri");
    const cJSON *item = get(answer->json, "mbsUserServiceAnmt");
    const cJSON *retained = get(get(get(answer->json, "redMbsServAreaInfo"),
                DISTRIBUTION_SESSION), "reducedMbsServArea");

    if (cJSON_IsObject(retained))
        nef_json_set(txn->state, "retained", cJSON_Duplicate(retained, true));
    if (nef_self()->group_message.is_push && ingest_uri)
        nef_json_set_string(
                txn->resource->upstream, "ingestUri", ingest_uri);
    if (!cJSON_IsObject(item)) return false;

    nef_json_set(txn->state, "announcement", cJSON_Duplicate(item, true));
    return true;
}

static void session_created(nef_txn_t *txn, nef_answer_t *answer)
{
    static const char *const events[] = {
        "USER_DATA_ING_SESS_TERMINATED", "DIST_SESS_SERV_MNGT_FAILURE",
        "DIST_SESS_POL_CRTL_FAILURE", "DATA_INGEST_FAILURE",
        /* only to push the file */
        "DIST_SESS_STARTING", "DIST_SESS_STARTED"
    };
    const int num_of_event = nef_self()->group_message.is_push ?
        OGS_ARRAY_SIZE(events) : OGS_ARRAY_SIZE(events) - 2;
    nef_resource_t *resource = txn->resource;
    const cJSON *failures = NULL;
    cJSON *json = NULL, *list = NULL, *item = NULL;
    const char *id = NULL;
    char *uri = NULL;
    int i;

    if (!is_created(answer)) {
        failures = get(answer->json, "causes");
        if (failures && failures->child &&
            !nef_json_string(answer->json, "cause"))
            cJSON_AddItemToObject(answer->json, "cause", cJSON_Duplicate(
                        get(failures->child, "cause"), true));
        fail_creation(txn, answer);
        return;
    }

    id = strrchr(answer->location, '/');
    cJSON_AddStringToObject(resource->upstream, "session", answer->location);
    take_announcement(txn, answer);

    json = cJSON_CreateObject();
    ogs_assert(json);
    cJSON_AddStringToObject(json, "mbsIngSessionId",
            id ? id + 1 : answer->location);
    list = cJSON_AddArrayToObject(json, "eventSubscs");
    for (i = 0; i < num_of_event; i++) {
        item = cJSON_CreateObject();
        ogs_assert(item);
        cJSON_AddStringToObject(item, "statusEvent", events[i]);
        cJSON_AddItemToArray(list, item);
    }
    uri = nef_callback_uri(NEF_CALLBACK_GROUP_MSG_STATUS, resource->ref);
    cJSON_AddStringToObject(json, "notifUri", uri);
    ogs_free(uri);

    send_to_mbsf(txn, OGS_SBI_HTTP_METHOD_POST,
            OpenAPI_service_name_nmbsf_mbs_ud_ingest, "status-subscriptions",
            json, subscribed);
}

static bool is_ingest_known(const nef_resource_t *resource)
{
    return !nef_self()->group_message.is_push ||
        nef_resource_upstream(resource, "ingestUri");
}

/*
 * TS 29.522 V19.8.0 table 5.29.5.2.3-1: “This attribute shall be present in the response to an MBS Group Message Delivery Creation request and may be present in the response to an MBS Group Message Delivery Modification request.”
 *
 * The MBSF gives the announcement only in the answer to an update, so the NEF asks for one that changes nothing.
 */
static void subscribed(nef_txn_t *txn, nef_answer_t *answer)
{
    cJSON *session = NULL, *patch = NULL;

    if (!is_created(answer)) {
        fail_creation(txn, answer);
        return;
    }
    cJSON_AddStringToObject(
            txn->resource->upstream, "subscription", answer->location);

    if (get(txn->state, "announcement") && is_ingest_known(txn->resource)) {
        complete(txn);
        return;
    }

    session = ingest_session(txn->resource, txn->body);
    patch = cJSON_CreateObject();
    ogs_assert(patch);
    cJSON_AddItemToObject(patch, "actPeriods",
            cJSON_DetachItemFromObjectCaseSensitive(session, "actPeriods"));
    cJSON_Delete(session);
    send_to_resource(txn, OGS_SBI_HTTP_METHOD_PATCH,
            OpenAPI_service_name_nmbsf_mbs_ud_ingest, "session",
            patch, announcement_asked);
}

static void announcement_asked(nef_txn_t *txn, nef_answer_t *answer)
{
    if (!NEF_IS_SUCCESS(answer->status) || !take_announcement(txn, answer))
        if (!get(txn->state, "announcement"))
            ogs_warn("The MBSF has no announcement for the group message");

    if (!is_ingest_known(txn->resource)) {
        ogs_error("The MBSF does not tell where to push the group message");
        undo_creation(txn->resource);
        nef_resource_remove(txn->resource);
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                NULL, "The message cannot be pushed to the MBSTF");
        return;
    }
    complete(txn);
}

/* The representation without what is only in the responses of the operations */
static void set_body(nef_resource_t *resource, const cJSON *body)
{
    static const char *const names[] =
        { "afId", "delStatus", "mbsUserServAnmt", "servAreaWithoutMbs" };
    cJSON *json = cJSON_Duplicate(body, true);
    int i;

    ogs_assert(json);
    for (i = 0; i < OGS_ARRAY_SIZE(names); i++)
        cJSON_DeleteItemFromObjectCaseSensitive(json, names[i]);
    cJSON_DeleteItemFromObjectCaseSensitive(json, "suppFeat");
    if (resource->has_features)
        cJSON_AddItemToObject(json, "suppFeat",
                nef_features_to_json(resource->features));

    cJSON_Delete(resource->body);
    resource->body = json;
}

/*
 * TS 23.247 V19.3.0 clause 7.5.1: “The NEF may further include the area where MBS is not supported within the MBS service area in the Nnef_MBSGroupMsgDelivery_Create response to the AF.”
 *
 * [Implementation-defined] Jaime (UPV): it is the places that the operator relates to no tracking area, and what the MB-SMF
 * takes out of the area, in the terms, places or tracking areas, of the AF. NULL if there is none.
 */
static cJSON *area_without_mbs(const nef_txn_t *txn)
{
    const cJSON *external = get(txn->resource->body, "mbsServArea");
    const cJSON *retained = get(txn->state, "retained");
    cJSON *result = nef_area_unknown_places(external);
    cJSON *asked = NULL, *lost = NULL, *places = NULL, *item = NULL;

    if (retained) {
        asked = service_area(txn->resource->body);
        lost = nef_area_subtract(asked, retained);
        cJSON_Delete(asked);
    }
    if (!lost || get(external, "taiList") || get(external, "ncgiList"))
        return lost ? lost : result;

    places = nef_area_to_external(external, lost);
    cJSON_Delete(lost);
    if (!result || !places)
        return result ? result : places;
    while ((item = cJSON_DetachItemFromArray(places->child, 0)))
        cJSON_AddItemToArray(result->child, item);
    cJSON_Delete(places);

    return result;
}

static cJSON *response(const nef_txn_t *txn)
{
    cJSON *json = cJSON_Duplicate(txn->resource->body, true);
    cJSON *area = area_without_mbs(txn);
    const cJSON *announcement = get(txn->state, "announcement");

    ogs_assert(json);
    if (area)
        cJSON_AddItemToObject(json, "servAreaWithoutMbs", area);
    if (announcement)
        cJSON_AddItemToObject(json, "mbsUserServAnmt",
                cJSON_Duplicate(announcement, true));

    return json;
}

static void complete(nef_txn_t *txn)
{
    nef_resource_t *resource = txn->resource;
    char *location = NULL;

    set_body(resource, txn->body);
    location = nef_resource_uri(
            txn->stream_id, txn->api->name, "deliveries", resource->ref);
    if (nef_txn_respond(txn, OGS_SBI_HTTP_STATUS_CREATED,
                response(txn), location)) {
        set_end(resource);
        push_file(resource);
    } else {
        ogs_warn("The AF left before its group message was accepted");
        undo_creation(resource);
        nef_resource_remove(resource);
    }
    ogs_free(location);
    nef_txn_remove(txn);
}

static void fail_creation(nef_txn_t *txn, nef_answer_t *answer)
{
    undo_creation(txn->resource);
    nef_resource_remove(txn->resource);
    nef_txn_relay_failure(txn, answer, causes);
}

static void undo_creation(nef_resource_t *resource)
{
    static const struct {
        OpenAPI_service_name_e service_name;
        const char *name;
    } steps[] = {
        { OpenAPI_service_name_nmbsf_mbs_ud_ingest, "subscription" },
        { OpenAPI_service_name_nmbsf_mbs_ud_ingest, "session" },
        { OpenAPI_service_name_nmbsf_mbs_us, "service" },
    };
    nef_request_t request;
    int i;

    for (i = 0; i < OGS_ARRAY_SIZE(steps); i++) {
        if (!nef_resource_upstream(resource, steps[i].name))
            continue;
        memset(&request, 0, sizeof(request));
        request.service_name = steps[i].service_name;
        request.method = OGS_SBI_HTTP_METHOD_DELETE;
        request.uri = nef_resource_upstream(resource, steps[i].name);
        nef_send_and_forget(&request);
    }
}

/* === Reading, update and deletion ========================================= */

static void handle_list(nef_txn_t *txn)
{
    nef_respond_collection(txn, NEF_RESOURCE_GROUP_MESSAGE);
}

/*
 * The state has "body", the delivery with the modifications, and "payload", the message that there was.
 */
static void updated(nef_txn_t *txn, nef_answer_t *answer)
{
    nef_resource_t *resource = txn->resource;

    if (!NEF_IS_SUCCESS(answer->status)) {
        nef_json_set_string(resource->upstream, "payload",
                nef_json_string(txn->state, "payload"));
        nef_txn_relay_failure(txn, answer, causes);
        return;
    }

    take_announcement(txn, answer);
    set_body(resource, get(txn->state, "body"));
    set_end(resource);
    nef_json_set_string(resource->upstream, "payload",
            nef_json_string(resource->body, "payload"));
    if (strcmp(nef_json_string(txn->state, "payload"),
                nef_resource_upstream(resource, "payload"))) {
        cJSON_DeleteItemFromObjectCaseSensitive(
                resource->upstream, "isPushed");
        push_file(resource);
    }
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_OK, response(txn));
}

/*
 * TS 23.247 V19.3.0 clause 7.5.2: “If the NEF pushes the updated file to the MBSTF, step 4 to step 5 can be skipped.”
 * TS 23.247 V19.3.0 clause 7.5.2: “If the MBSTF pulls the updated file from the NEF, the NEF updates MBS User Data Ingest Session on the MBSF as specified in TS 26.502 [18]. The update service operation needs to indicate an update of the file containing the updated group message.”
 */
static void handle_modify(nef_txn_t *txn)
{
    const nef_attribute_t *attribute = NULL;
    nef_resource_t *resource = txn->resource;
    cJSON *patch = cJSON_CreateObject(), *item = NULL;
    cJSON *body = NULL, *from = NULL, *to = NULL;
    nef_schema_error_t error;
    bool has_new_file;

    ogs_assert(patch);
    /* the attributes that MbsGroupMsgDelPatch does not have are ignored */
    for (attribute = txn->route->schema->attributes;
            attribute->name; attribute++) {
        item = cJSON_DetachItemFromObjectCaseSensitive(
                txn->body, attribute->name);
        if (item)
            cJSON_AddItemToObject(patch, attribute->name, item);
    }
    body = cJSON_Duplicate(resource->body, true);
    /* an area in places instead of tracking areas, or the opposite */
    if (get(patch, "mbsServArea"))
        cJSON_DeleteItemFromObjectCaseSensitive(body, "mbsServArea");
    body = nef_json_merge(body, patch);
    cJSON_Delete(patch);
    cJSON_AddItemToObject(txn->state, "body", body);

    if (!nef_schema_check(&nef_schema_group_msg_delivery, body, &error)) {
        nef_txn_fail_schema(txn, &error);
        return;
    }
    if (!check_delivery(txn, body))
        return;

    to = ingest_session(resource, body);
    from = ingest_session(resource, resource->body);
    has_new_file = strcmp(nef_json_string(body, "payload"),
            nef_resource_upstream(resource, "payload")) != 0;
    if (has_new_file && !nef_self()->group_message.is_push)
        cJSON_DeleteItemFromObjectCaseSensitive(
                cJSON_GetObjectItemCaseSensitive(
                    cJSON_GetObjectItemCaseSensitive(from, "mbsDisSessInfos"),
                    DISTRIBUTION_SESSION), "objDistrInfo");
    patch = nef_ingest_session_patch(from, to);
    cJSON_Delete(from);
    cJSON_Delete(to);

    cJSON_AddStringToObject(txn->state, "payload",
            nef_resource_upstream(resource, "payload"));
    /* the MBSTF may pull it before the MBSF answers */
    if (!nef_self()->group_message.is_push)
        nef_json_set_string(resource->upstream, "payload",
                nef_json_string(body, "payload"));

    if (!patch->child) {
        nef_answer_t done = { .status = OGS_SBI_HTTP_STATUS_NO_CONTENT };

        cJSON_Delete(patch);
        updated(txn, &done);
        return;
    }
    send_to_resource(txn, OGS_SBI_HTTP_METHOD_PATCH,
            OpenAPI_service_name_nmbsf_mbs_ud_ingest, "session",
            patch, updated);
}

static void delete_pushed_file(nef_resource_t *resource);
static void session_deleted(nef_txn_t *txn, nef_answer_t *answer);

static void handle_delete(nef_txn_t *txn)
{
    /* the AF cancels the delivery */
    if (txn->api)
        delete_pushed_file(txn->resource);
    send_to_resource(txn, OGS_SBI_HTTP_METHOD_DELETE,
            OpenAPI_service_name_nmbsf_mbs_ud_ingest, "session",
            NULL, session_deleted);
}

static void session_deleted(nef_txn_t *txn, nef_answer_t *answer)
{
    nef_resource_t *resource = txn->resource;

    /* what is not there is deleted; at the end of a delivery nobody waits */
    if (!NEF_IS_SUCCESS(answer->status) &&
        answer->status != OGS_SBI_HTTP_STATUS_NOT_FOUND && txn->api) {
        nef_txn_relay_failure(txn, answer, causes);
        return;
    }

    cJSON_DeleteItemFromObjectCaseSensitive(resource->upstream, "session");
    undo_creation(resource);
    nef_resource_remove(resource);
    if (txn->api)
        nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
    else
        nef_txn_remove(txn);
}

/* === Status =============================================================== */

/*
 * [Implementation-defined] Jaime (UPV): the delivery is successful if its MBS User Data Ingest Session ends without a
 * failure. Then the NEF removes it, with what it created in the MBSF.
 */
static void notify_status(nef_resource_t *resource, bool is_successful)
{
    cJSON *body = NULL;

    /* the AF is told only once */
    if (nef_json_is_true(resource->upstream, "isNotified"))
        return;
    cJSON_AddTrueToObject(resource->upstream, "isNotified");

    body = cJSON_CreateObject();
    ogs_assert(body);
    cJSON_AddBoolToObject(body, "delStatus", is_successful);
    nef_notify(nef_json_string(resource->body, "notifUri"), body);
}

void nef_handle_group_msg_status(nef_txn_t *txn)
{
    nef_resource_t *resource = txn->resource;
    const cJSON *item = NULL;
    ogs_pool_id_t id = resource->id;
    bool is_failed = false, is_over = false, is_starting = false;

    cJSON_ArrayForEach(item, get(txn->body, "eventNotifs")) {
        const char *event = nef_json_string(item, "statusEvent");

        /* the last two are the same event: TS 29.580 clause 6.2.6.3.4 */
        if (strstr(event, "FAILURE"))
            is_failed = true;
        else if (!strcmp(event, "USER_DATA_ING_SESS_TERMINATED") ||
                !strcmp(event, "SESSION_TERMINATED"))
            is_over = true;
        else if (!strcmp(event, "DIST_SESS_STARTING") ||
                !strcmp(event, "DIST_SESS_STARTED"))
            is_starting = true;
    }
    if (is_starting && !is_over)
        push_file(resource);
    /* the MBSTF never had the message */
    if (nef_self()->group_message.is_push &&
        !nef_json_is_true(resource->upstream, "isPushed") && is_over)
        is_failed = true;

    nef_txn_respond(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    if (is_failed || is_over)
        notify_status(resource, !is_failed);
    nef_txn_remove(txn);

    /* another transaction may have removed it */
    resource = nef_resource_find_by_id(id);
    if (is_over && resource)
        nef_resource_start(resource, handle_delete);
}

static void give_up(nef_txn_t *txn)
{
    notify_status(txn->resource, false);
    handle_delete(txn);
}

static void delivery_expired(ogs_pool_id_t id)
{
    nef_resource_t *resource = nef_resource_find_by_id(id);

    if (resource) {
        ogs_warn("The MBSF did not notify the end of a group message");
        nef_resource_start(resource, give_up);
    }
}

/* === File ================================================================= */

static uint8_t *file_of(const nef_resource_t *resource, int *size)
{
    const char *payload = nef_resource_upstream(resource, "payload");
    uint8_t *content = NULL;

    *size = ogs_base64_decoded_size(payload);
    ogs_assert(*size > 0);
    /* the library may print it */
    content = ogs_malloc(*size + 1);
    ogs_assert(content);
    content[*size] = 0;
    ogs_assert(*size == ogs_base64_decode_to_buffer(content, *size, payload));

    return content;
}

/*
 * Without waiting for the transaction that uses the delivery: the MBSTF may read the file before the MBSF answers.
 */
static void handle_file(nef_txn_t *txn)
{
    const nef_resource_t *resource =
        nef_resource_find(NEF_RESOURCE_GROUP_MESSAGE, txn->variable);
    uint8_t *content = NULL;
    int size;

    if (!resource || !nef_resource_upstream(resource, "payload")) {
        nef_resource_not_found(txn, NEF_RESOURCE_GROUP_MESSAGE);
        return;
    }

    content = file_of(resource, &size);
    nef_txn_respond_content(txn, content, size, FILE_CONTENT_TYPE);
    nef_txn_remove(txn);
}

typedef struct push_s {
    ogs_pool_id_t resource_id;
    char *payload;              /* that is pushed */
} push_t;

static bool send_to_mbstf(const nef_resource_t *resource, const char *method,
        ogs_sbi_client_cb_f cb, void *data);
static int file_pushed(int status, ogs_sbi_response_t *response, void *data);
static int file_deleted(int status, ogs_sbi_response_t *response, void *data);

/*
 * TS 26.502 V19.6.0 clause B.2.2: “Figure B.2.2-1 illustrates a setup in which the MBS Application Provider (AF/AS) pushes objects directly into the MBSTF at Nmb8 using HTTP PUT.”
 *
 * [Implementation-defined] Jaime (UPV): the file is pushed when the delivery is accepted, and after each change of the
 * message. If the MBSTF does not take it, it is pushed again when the MBSF tells that the distribution session starts.
 */
static void push_file(nef_resource_t *resource)
{
    push_t *push = NULL;

    /* one at a time: the last message is the one that stays */
    if (!nef_self()->group_message.is_push ||
        nef_json_is_true(resource->upstream, "isPushed") ||
        nef_json_is_true(resource->upstream, "isPushing"))
        return;

    push = ogs_calloc(1, sizeof(*push));
    ogs_assert(push);
    push->resource_id = resource->id;
    push->payload = ogs_strdup(nef_resource_upstream(resource, "payload"));
    ogs_assert(push->payload);

    if (!send_to_mbstf(
                resource, OGS_SBI_HTTP_METHOD_PUT, file_pushed, push)) {
        ogs_free(push->payload);
        ogs_free(push);
        return;
    }
    nef_json_set(resource->upstream, "isPushing", cJSON_CreateTrue());
}

static int file_pushed(int status, ogs_sbi_response_t *response, void *data)
{
    push_t *push = data;
    nef_resource_t *resource = nef_resource_find_by_id(push->resource_id);
    bool is_taken = status == OGS_OK && response &&
        NEF_IS_SUCCESS(response->status);

    if (!is_taken)
        ogs_warn("The MBSTF does not take the group message [%d]",
                response ? response->status : 0);
    if (response)
        ogs_sbi_response_free(response);

    if (resource) {
        bool is_current = !strcmp(push->payload,
                nef_resource_upstream(resource, "payload"));

        cJSON_DeleteItemFromObjectCaseSensitive(
                resource->upstream, "isPushing");
        if (!is_current)
            push_file(resource);
        else if (is_taken)
            nef_json_set(resource->upstream, "isPushed", cJSON_CreateTrue());
    }
    ogs_free(push->payload);
    ogs_free(push);

    return OGS_OK;
}

/*
 * TS 23.247 V19.3.0 clause 7.5.3: “If the NEF pushed the file previously to the MBSTF, the NEF may send HTTP DELETE to the MBSTF to cancel the file delivery.”
 */
static void delete_pushed_file(nef_resource_t *resource)
{
    if (!nef_json_is_true(resource->upstream, "isPushed"))
        return;
    if (send_to_mbstf(
                resource, OGS_SBI_HTTP_METHOD_DELETE, file_deleted, NULL))
        cJSON_DeleteItemFromObjectCaseSensitive(
                resource->upstream, "isPushed");
}

static int file_deleted(int status, ogs_sbi_response_t *response, void *data)
{
    /* the end of the session stops the delivery anyway */
    if (!response || !NEF_IS_SUCCESS(response->status))
        ogs_warn("The MBSTF does not delete the group message [%d]",
                response ? response->status : 0);
    if (response)
        ogs_sbi_response_free(response);

    return OGS_OK;
}

/*
 * The ingest server is not a service of the SBI: the NEF sends to it directly.
 * TS 26.517 V19.3.0 clause 8.2.1.1: “Content interfaces at reference points specified in the present document shall expose an HTTP/1.1 [21] endpoint to API clients.”
 */
static bool send_to_mbstf(const nef_resource_t *resource, const char *method,
        ogs_sbi_client_cb_f cb, void *data)
{
    const char *base = nef_resource_upstream(resource, "ingestUri");
    ogs_sbi_client_t *client = nef_af_client(base);
    ogs_sbi_request_t *request = NULL;
    int size = 0;
    bool rc;

    if (!client) return false;

    request = ogs_sbi_request_new();
    ogs_assert(request);
    request->h.method = ogs_strdup(method);
    request->h.uri = ogs_msprintf("%s%s%s", base,
            base[strlen(base) - 1] == '/' ? "" : "/", resource->ref);
    ogs_assert(request->h.uri);
    if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT)) {
        request->http.content = (char *)file_of(resource, &size);
        request->http.content_length = size;
        ogs_sbi_header_set(request->http.headers,
                OGS_SBI_CONTENT_TYPE, FILE_CONTENT_TYPE);
    }
    ogs_sbi_header_set(request->http.headers, OGS_SBI_USER_AGENT,
            OpenAPI_nf_type_ToString(OpenAPI_nf_type_NEF));

    rc = ogs_sbi_client_send_request(client, cb, request, data);
    ogs_sbi_request_free(request);
    if (!rc)
        ogs_error("Cannot send %s to the ingest server [%s]", method, base);

    return rc;
}

/* === APIs ================================================================= */

static const nef_route_t routes[] = {
    { OGS_SBI_HTTP_METHOD_GET, "deliveries", handle_list,
        .type = NEF_RESOURCE_NONE },
    { OGS_SBI_HTTP_METHOD_POST, "deliveries", handle_create,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_group_msg_delivery },
    { OGS_SBI_HTTP_METHOD_GET, "deliveries/{}",
        nef_handle_get, .type = NEF_RESOURCE_GROUP_MESSAGE },
    { OGS_SBI_HTTP_METHOD_PATCH, "deliveries/{}",
        handle_modify, .type = NEF_RESOURCE_GROUP_MESSAGE,
        .content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE,
        .schema = &nef_schema_group_msg_delivery_patch },
    { OGS_SBI_HTTP_METHOD_DELETE, "deliveries/{}",
        handle_delete, .type = NEF_RESOURCE_GROUP_MESSAGE },
    { NULL },
};

const nef_api_t nef_api_group_msg = {
    .name = "3gpp-mbs-group-msg",
    .service_name = OpenAPI_service_name__3gpp_mbs_group_msg,
    .version = "1.1.0",
    .routes = routes,
};

static const nef_route_t file_routes[] = {
    { OGS_SBI_HTTP_METHOD_GET, FILE_PATH "/{}", handle_file,
        .content_type = FILE_CONTENT_TYPE },
    { NULL },
};

const nef_api_t nef_api_group_msg_file = {
    .name = FILE_API_NAME,
    .is_public = true,
    .routes = file_routes,
};
