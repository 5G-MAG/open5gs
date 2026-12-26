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

/* The subscriptions to the events of the MBS sessions, of the API of TS 29.522 clause 5.20 */

#include "mbs-session.h"
#include "event.h"
#include "mb-smf.h"
#include "mbs-tmgi.h"
#include "notify.h"

/* TS 29.571 clause 5.9.4.7: only in requests */
static const char *const write_only[] = {
    "notifyUri", "notifyCorrelationId", "nfcInstanceId"
};

static const cJSON *get(const cJSON *json, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(json, name);
}

cJSON *nef_mbs_subsc_to_upstream(const cJSON *subscription, const char *ref)
{
    cJSON *upstream = cJSON_Duplicate(subscription, true);
    char *uri = nef_callback_uri(NEF_CALLBACK_MBS_SESSION_STATUS, ref);

    ogs_assert(upstream);
    nef_json_set_string(upstream, "notifyUri", uri);
    nef_json_set_string(upstream, "nfcInstanceId",
            ogs_sbi_self()->nf_instance->id);
    cJSON_DeleteItemFromObjectCaseSensitive(upstream, "notifyCorrelationId");
    cJSON_DeleteItemFromObjectCaseSensitive(upstream, "mbsSessionSubscUri");
    ogs_free(uri);

    return upstream;
}

static void subscription_expired(ogs_pool_id_t id)
{
    nef_resource_t *resource = nef_resource_find_by_id(id);

    if (resource)
        nef_resource_remove(resource);
}

/*
 * [Implementation-defined] Jaime (UPV): after the end of its session, a subscription stays as long as a message may
 * take, because the MB-SMF may notify the last events of the session later.
 */
void nef_mbs_subsc_end(nef_resource_t *resource)
{
    nef_resource_set_expiry(resource,
            ogs_time_now() + ogs_local_conf()->time.message.duration,
            subscription_expired);
}

nef_resource_t *nef_mbs_subsc_add(const char *ref, const char *af_id,
        const cJSON *subscription, const cJSON *created,
        const char *uri, const nef_resource_t *session)
{
    nef_resource_t *resource = NULL;
    const char *expiry_time = nef_json_string(created, "expiryTime");
    cJSON *json = NULL;
    ogs_time_t time;
    int i;

    /* the MB-SMF did not create it */
    if (!uri) return NULL;

    resource = nef_resource_add_free(
            NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION, ref);
    if (!resource) return NULL;

    resource->af_id = ogs_strdup(af_id);
    cJSON_AddStringToObject(resource->upstream, "subscription", uri);
    cJSON_AddStringToObject(resource->upstream, "notifyUri",
            nef_json_string(subscription, "notifyUri"));
    if (get(subscription, "notifyCorrelationId"))
        cJSON_AddItemToObject(resource->upstream, "notifyCorrelationId",
                cJSON_Duplicate(
                    get(subscription, "notifyCorrelationId"), true));
    if (session)
        cJSON_AddStringToObject(
                resource->upstream, "sessionRef", session->ref);

    json = cJSON_Duplicate(subscription, true);
    ogs_assert(json);
    for (i = 0; i < OGS_ARRAY_SIZE(write_only); i++)
        cJSON_DeleteItemFromObjectCaseSensitive(json, write_only[i]);
    if (get(created, "eventList"))
        nef_json_set(json, "eventList",
                cJSON_Duplicate(get(created, "eventList"), true));
    cJSON_DeleteItemFromObjectCaseSensitive(json, "expiryTime");
    if (expiry_time)
        cJSON_AddStringToObject(json, "expiryTime", expiry_time);

    resource->body = cJSON_CreateObject();
    cJSON_AddStringToObject(resource->body, "afId", af_id);
    cJSON_AddItemToObject(resource->body, "subscription", json);

    if (expiry_time &&
        ogs_sbi_time_from_string(&time, (char *)expiry_time))
        nef_resource_set_expiry(resource, time, subscription_expired);

    return resource;
}

/* === Creation ============================================================= */

static void subscribe(nef_txn_t *txn);
static void subscribed(nef_txn_t *txn, nef_answer_t *answer);

void nef_handle_mbs_subsc_create(nef_txn_t *txn)
{
    const cJSON *subscription = get(txn->body, "subscription");
    const cJSON *id = get(subscription, "mbsSessionId");
    const nef_resource_t *session = NULL;
    nef_mb_smf_criteria_t criteria;
    char ref[OGS_UUID_FORMATTED_LENGTH + 1];

    /*
     * TS 29.571 V19.8.0 table 5.9.4.7-1: “This IE shall be present, except for an MBS session subscription request that is sent within an MBS session creation request.”
     */
    if (!id) {
        nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "MANDATORY_IE_MISSING", "/subscription/mbsSessionId",
                "is missing");
        return;
    }

    nef_resource_new_ref(ref);
    cJSON_AddStringToObject(txn->state, "ref", ref);

    session = nef_mbs_session_find(id, get(subscription, "areaSessionId"));
    if (session && nef_resource_upstream(session, "mbSmfId")) {
        cJSON_AddStringToObject(txn->state, "mbSmfId",
                nef_resource_upstream(session, "mbSmfId"));
        subscribe(txn);
        return;
    }

    memset(&criteria, 0, sizeof(criteria));
    criteria.mbs_session_id = id;
    nef_mb_smf_select(txn, &criteria, subscribe);
}

static void subscribe(nef_txn_t *txn)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_mbssession;
    request.method = OGS_SBI_HTTP_METHOD_POST;
    request.component[0] = "mbs-sessions";
    request.component[1] = "subscriptions";
    request.nf_instance_id = nef_mb_smf_id(txn);
    request.body = cJSON_CreateObject();
    cJSON_AddItemToObject(request.body, "subscription",
            nef_mbs_subsc_to_upstream(get(txn->body, "subscription"),
                nef_json_string(txn->state, "ref")));
    nef_txn_send(txn, &request, subscribed);
}

static void unsubscribe(const char *uri)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_mbssession;
    request.method = OGS_SBI_HTTP_METHOD_DELETE;
    request.uri = uri;
    nef_send_and_forget(&request);
}

static void subscribed(nef_txn_t *txn, nef_answer_t *answer)
{
    nef_resource_t *resource = NULL;
    cJSON *response = NULL;
    const cJSON *events = get(answer->json, "eventList");
    char *location = NULL;

    if (!NEF_IS_SUCCESS(answer->status) || !answer->location) {
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    resource = nef_mbs_subsc_add(nef_json_string(txn->state, "ref"),
            nef_json_string(txn->body, "afId"),
            get(txn->body, "subscription"),
            get(answer->json, "subscription"), answer->location, NULL);
    if (!resource) {
        unsubscribe(answer->location);
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                "INSUFFICIENT_RESOURCES", NULL);
        return;
    }

    response = cJSON_Duplicate(resource->body, true);
    cJSON_AddStringToObject(response, "subscriptionId", resource->ref);
    location = nef_resource_uri(txn->stream_id, txn->api->name,
            "mbs-sessions/subscriptions", resource->ref);
    if (!nef_txn_respond(txn,
                OGS_SBI_HTTP_STATUS_CREATED, response, location)) {
        unsubscribe(answer->location);
        nef_resource_remove(resource);
    } else if (events) {
        /* the response has no place for what the MB-SMF already reports */
        nef_mbs_session_notify(resource, events);
    }
    ogs_free(location);
    nef_txn_remove(txn);
}

/* === Reading and deletion ================================================= */

void nef_handle_mbs_subsc_list(nef_txn_t *txn)
{
    nef_respond_collection(txn, NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION);
}

static void unsubscribed(nef_txn_t *txn, nef_answer_t *answer)
{
    /* what is not there is deleted */
    if (!NEF_IS_SUCCESS(answer->status) &&
        answer->status != OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        nef_txn_relay_failure(txn, answer, nef_mbs_session_causes);
        return;
    }

    nef_resource_remove(txn->resource);
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
}

void nef_handle_mbs_subsc_delete(nef_txn_t *txn)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_mbssession;
    request.method = OGS_SBI_HTTP_METHOD_DELETE;
    request.uri = nef_resource_upstream(txn->resource, "subscription");
    nef_txn_send(txn, &request, unsubscribed);
}

/* === Notifications ======================================================== */

/* events is the MbsSessionEventReportList of the MB-SMF. */
void nef_mbs_session_notify(nef_resource_t *resource, const cJSON *events)
{
    cJSON *body = cJSON_CreateObject();
    cJSON *list = cJSON_Duplicate(events, true);

    ogs_assert(body && list);
    cJSON_DeleteItemFromObjectCaseSensitive(list, "notifyCorrelationId");
    if (get(resource->upstream, "notifyCorrelationId"))
        cJSON_AddItemToObject(list, "notifyCorrelationId", cJSON_Duplicate(
                get(resource->upstream, "notifyCorrelationId"), true));
    cJSON_AddItemToObject(body, "eventList", list);

    nef_notify(nef_resource_upstream(resource, "notifyUri"), body);
}

/*
 * TS 29.522 V19.8.0 clause 4.4.29.3.7: “In order to send an MBS Session status event(s) notification, the NEF shall send a Nnef_MBSSession_StatusNotify request to the AF using the HTTP POST method and targeting the notification URI provided by the AF during the corresponding MBS session subscription creation/modification, with the request body including the MbsSessionStatusNotif data structure that shall contain:”
 */
void nef_handle_mbs_session_status(nef_txn_t *txn)
{
    nef_resource_t *resource = txn->resource, *session = NULL;
    const cJSON *events = get(txn->body, "eventList"), *event = NULL;
    const char *ref = nef_resource_upstream(resource, "sessionRef");
    bool is_released = false;

    nef_txn_respond(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL);
    nef_mbs_session_notify(resource, events);

    cJSON_ArrayForEach(event, get(events, "eventReportList"))
        if (!strcmp(nef_json_string(event, "eventType"),
                    "MBS_REL_TMGI_EXPIRY"))
            is_released = true;

    if (is_released) {
        session = ref ? nef_resource_find(NEF_RESOURCE_MBS_SESSION, ref) :
            nef_mbs_session_find(
                    get(get(resource->body, "subscription"), "mbsSessionId"),
                    get(get(resource->body, "subscription"),
                        "areaSessionId"));
        nef_mbs_subsc_end(resource);
    }
    nef_txn_remove(txn);

    if (session)
        nef_mbs_session_released(session);
}
