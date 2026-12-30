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

/* The API of TS 29.522 clause 5.19, over Nmbsmf_TMGI (TS 29.532) */

#include "mbs-tmgi.h"
#include "area.h"
#include "event.h"
#include "mb-smf.h"
#include "northbound.h"
#include "notify.h"

#define NOTIFICATION_TEST_EVENT 2

static OGS_POOL(nef_tmgi_pool, nef_tmgi_t);
static OGS_LIST(nef_tmgi_list);

static void handle_allocate(nef_txn_t *txn);
static void handle_deallocate(nef_txn_t *txn);

static const nef_route_t routes[] = {
    { OGS_SBI_HTTP_METHOD_POST, "allocate", handle_allocate,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_tmgi_alloc_request },
    { OGS_SBI_HTTP_METHOD_POST, "deallocate", handle_deallocate,
        .content_type = OGS_SBI_CONTENT_JSON_TYPE,
        .schema = &nef_schema_tmgi_dealloc_request },
    { NULL },
};

/*
 * [Not implemented] Jaime (UPV): Notification_websocket, because its response needs a websocketUri and
 * TmgiAllocResponse has no attribute for it (TS 29.122 clause 5.2.5.4, TS 29.522 clause 5.19.5).
 */
const nef_api_t nef_api_mbs_tmgi = {
    .name = "3gpp-mbs-tmgi",
    .service_name = OpenAPI_service_name__3gpp_mbs_tmgi,
    .version = "1.2.0",
    .features = 1 << (NOTIFICATION_TEST_EVENT - 1),
    .routes = routes,
};

static const nef_cause_t causes[] = {
    { "UNKNOWN_TMGI", "UNKNOWN_TMGI", OGS_SBI_HTTP_STATUS_NOT_FOUND },
    { NULL },
};

static bool group_by_mb_smf(nef_txn_t *txn, const cJSON *tmgis);

/* === Allocation, and refresh of the expiry time =========================== */

static void refresh_next_group(nef_txn_t *txn);
static void refreshed(nef_txn_t *txn, nef_answer_t *answer);
static void allocate_new(nef_txn_t *txn);
static void allocated(nef_txn_t *txn, nef_answer_t *answer);
static bool take_tmgis(nef_txn_t *txn, nef_answer_t *answer);
static void finish_allocation(nef_txn_t *txn);

static void handle_allocate(nef_txn_t *txn)
{
    const cJSON *params =
        cJSON_GetObjectItemCaseSensitive(txn->body, "tmgiParams");
    const cJSON *external =
        cJSON_GetObjectItemCaseSensitive(txn->body, "extMbsServiceArea");
    cJSON *area = NULL;

    if (external) {
        area = nef_area_from_external(external);
        if (!area) {
            nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN,
                    "MBS_SERVICE_AREA_NOT_SUPPORTED", NULL);
            return;
        }
        cJSON_AddItemToObject(txn->state, "area", area);
    }

    if (!group_by_mb_smf(txn,
                cJSON_GetObjectItemCaseSensitive(params, "tmgiList")))
        return;

    cJSON_AddArrayToObject(
            cJSON_AddObjectToObject(txn->state, "tmgiInfo"), "tmgiList");
    refresh_next_group(txn);
}

/* The new TMGIs are the last step: a refresh that fails leaves none that the AF does not know. */
static void refresh_next_group(nef_txn_t *txn)
{
    const cJSON *group = cJSON_GetArrayItem(
            cJSON_GetObjectItemCaseSensitive(txn->state, "groups"),
            txn->step);
    const cJSON *area = NULL;
    nef_mb_smf_criteria_t criteria;
    nef_request_t request;

    if (group) {
        memset(&request, 0, sizeof(request));
        request.service_name = OpenAPI_service_name_nmbsmf_tmgi;
        request.method = OGS_SBI_HTTP_METHOD_POST;
        request.component[0] = "tmgi";
        request.nf_instance_id = nef_json_string(group, "mbSmfId");
        request.body = cJSON_CreateObject();
        cJSON_AddItemToObject(request.body, "tmgiList", cJSON_Duplicate(
                    cJSON_GetObjectItemCaseSensitive(group, "tmgis"), true));
        nef_txn_send(txn, &request, refreshed);
        return;
    }

    if (!cJSON_GetObjectItemCaseSensitive(
                cJSON_GetObjectItemCaseSensitive(txn->body, "tmgiParams"),
                "tmgiNumber")) {
        finish_allocation(txn);
        return;
    }

    area = cJSON_GetObjectItemCaseSensitive(txn->state, "area");
    memset(&criteria, 0, sizeof(criteria));
    criteria.area = area ? area :
        cJSON_GetObjectItemCaseSensitive(txn->body, "mbsServiceArea");
    criteria.external_area =
        cJSON_GetObjectItemCaseSensitive(txn->body, "extMbsServiceArea");
    nef_mb_smf_select(txn, &criteria, allocate_new);
}

static void refreshed(nef_txn_t *txn, nef_answer_t *answer)
{
    if (!take_tmgis(txn, answer))
        return;

    txn->step++;
    refresh_next_group(txn);
}

static void allocate_new(nef_txn_t *txn)
{
    nef_request_t request;

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_tmgi;
    request.method = OGS_SBI_HTTP_METHOD_POST;
    request.component[0] = "tmgi";
    request.nf_instance_id = nef_mb_smf_id(txn);
    request.body = cJSON_CreateObject();
    cJSON_AddItemToObject(request.body, "tmgiNumber", cJSON_Duplicate(
            cJSON_GetObjectItemCaseSensitive(
                cJSON_GetObjectItemCaseSensitive(txn->body, "tmgiParams"),
                "tmgiNumber"), true));
    nef_txn_send(txn, &request, allocated);
}

static void allocated(nef_txn_t *txn, nef_answer_t *answer)
{
    if (take_tmgis(txn, answer))
        finish_allocation(txn);
}

/* False, with the end of the transaction, if the MB-SMF did not give them */
static bool take_tmgis(nef_txn_t *txn, nef_answer_t *answer)
{
    cJSON *info = cJSON_GetObjectItemCaseSensitive(txn->state, "tmgiInfo");
    cJSON *list = cJSON_GetObjectItemCaseSensitive(info, "tmgiList");
    const char *time = nef_json_string(answer->json, "expirationTime");
    const char *nid = nef_json_string(answer->json, "nid");
    const char *previous = nef_json_string(info, "expirationTime");
    ogs_time_t new_time = 0, previous_time = 0;
    const cJSON *tmgi = NULL;

    if (!NEF_IS_SUCCESS(answer->status)) {
        nef_txn_relay_failure(txn, answer, causes);
        return false;
    }
    if (!cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(
                    answer->json, "tmgiList")) || !time ||
        !ogs_sbi_time_from_string(&new_time, (char *)time)) {
        ogs_error("The MB-SMF gives no TMGI or no expiration time");
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                "UNSPECIFIED_NF_FAILURE", NULL);
        return false;
    }

    cJSON_ArrayForEach(tmgi,
            cJSON_GetObjectItemCaseSensitive(answer->json, "tmgiList")) {
        if (!nef_json_string(tmgi, "mbsServiceId"))
            continue;
        cJSON_AddItemToArray(list, cJSON_Duplicate(tmgi, true));
        nef_tmgi_store(tmgi, nef_json_string(txn->body, "afId"),
                answer->nf_instance_id,
                nef_json_string(txn->body, "notificationUri"), time);
    }

    /*
     * [Implementation-defined] Jaime (UPV): the response has only one time; if the TMGIs are of several MB-SMFs, it is
     * the first one at which some TMGI expires.
     */
    if (!previous ||
        (ogs_sbi_time_from_string(&previous_time, (char *)previous) &&
         new_time < previous_time))
        nef_json_set_string(info, "expirationTime", time);
    if (nid)
        nef_json_set_string(info, "nid", nid);

    return true;
}

static void finish_allocation(nef_txn_t *txn)
{
    const char *notification_uri =
        nef_json_string(txn->body, "notificationUri");
    cJSON *response = cJSON_CreateObject();
    char *subscription = NULL;

    ogs_assert(response);
    cJSON_AddItemToObject(response, "tmgiInfo",
            cJSON_DetachItemFromObjectCaseSensitive(txn->state, "tmgiInfo"));
    nef_add_features(txn, response);

    subscription = nef_resource_uri(txn->stream_id,
            nef_api_mbs_tmgi.name, "allocate", NULL);
    nef_txn_respond(txn, OGS_SBI_HTTP_STATUS_OK, response, NULL);

    if (notification_uri &&
        OGS_SBI_FEATURES_IS_SET(txn->features, NOTIFICATION_TEST_EVENT) &&
        nef_json_is_true(txn->body, "requestTestNotification"))
        nef_notify_test(notification_uri, subscription);

    ogs_free(subscription);
    nef_txn_remove(txn);
}

/* === Deallocation ========================================================= */

static void deallocate_next_group(nef_txn_t *txn);
static void deallocated(nef_txn_t *txn, nef_answer_t *answer);

static void handle_deallocate(nef_txn_t *txn)
{
    if (!group_by_mb_smf(txn,
                cJSON_GetObjectItemCaseSensitive(txn->body, "tmgis")))
        return;

    deallocate_next_group(txn);
}

static void deallocate_next_group(nef_txn_t *txn)
{
    const cJSON *group = cJSON_GetArrayItem(
            cJSON_GetObjectItemCaseSensitive(txn->state, "groups"),
            txn->step);
    nef_request_t request;
    char *tmgis = NULL;

    if (!group) {
        nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
        return;
    }

    tmgis = cJSON_PrintUnformatted(
            cJSON_GetObjectItemCaseSensitive(group, "tmgis"));
    ogs_assert(tmgis);

    memset(&request, 0, sizeof(request));
    request.service_name = OpenAPI_service_name_nmbsmf_tmgi;
    request.method = OGS_SBI_HTTP_METHOD_DELETE;
    request.component[0] = "tmgi";
    request.param[0].name = "tmgi-list";
    request.param[0].value = tmgis;
    request.nf_instance_id = nef_json_string(group, "mbSmfId");
    nef_txn_send(txn, &request, deallocated);
    ogs_free(tmgis);
}

static void deallocated(nef_txn_t *txn, nef_answer_t *answer)
{
    const cJSON *group = cJSON_GetArrayItem(
            cJSON_GetObjectItemCaseSensitive(txn->state, "groups"),
            txn->step);
    const cJSON *tmgi = NULL;

    if (!NEF_IS_SUCCESS(answer->status)) {
        nef_txn_relay_failure(txn, answer, causes);
        return;
    }

    cJSON_ArrayForEach(tmgi, cJSON_GetObjectItemCaseSensitive(group, "tmgis"))
        nef_tmgi_forget(tmgi);

    txn->step++;
    deallocate_next_group(txn);
}

/*
 * Leaves in state "groups" the TMGIs that each MB-SMF gave; the ones that the NEF does not know, as after it starts
 * anew, are for the MB-SMF that the discovery gives. False, with the end of the transaction, if one is of another AF.
 */
static bool group_by_mb_smf(nef_txn_t *txn, const cJSON *tmgis)
{
    const char *af_id = nef_json_string(txn->body, "afId");
    cJSON *groups = cJSON_AddArrayToObject(txn->state, "groups");
    const cJSON *item = NULL;

    cJSON_ArrayForEach(item, tmgis) {
        const nef_tmgi_t *tmgi = nef_tmgi_find(item);
        const char *mb_smf_id = tmgi ? tmgi->mb_smf_id : NULL;
        cJSON *group = NULL;

        if (tmgi && strcmp(tmgi->af_id, af_id) != 0) {
            nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL,
                    "A TMGI was allocated to another AF");
            return false;
        }

        cJSON_ArrayForEach(group, groups) {
            const char *id = nef_json_string(group, "mbSmfId");

            if (id && mb_smf_id ? !strcmp(id, mb_smf_id) : id == mb_smf_id)
                break;
        }
        if (!group) {
            group = cJSON_CreateObject();
            if (mb_smf_id)
                cJSON_AddStringToObject(group, "mbSmfId", mb_smf_id);
            cJSON_AddArrayToObject(group, "tmgis");
            cJSON_AddItemToArray(groups, group);
        }
        cJSON_AddItemToArray(
                cJSON_GetObjectItemCaseSensitive(group, "tmgis"),
                cJSON_Duplicate(item, true));
    }

    return true;
}

/* === The TMGIs, and their expiry ========================================== */

static void remove_tmgi(nef_tmgi_t *tmgi);
static void timer_expired(void *data);
static void notify_expiry(ogs_pool_id_t id);

void nef_tmgi_init(void)
{
    ogs_pool_init(&nef_tmgi_pool, ogs_app()->pool.sess);
    ogs_list_init(&nef_tmgi_list);
}

void nef_tmgi_final(void)
{
    nef_tmgi_t *tmgi = NULL, *next_tmgi = NULL;

    ogs_list_for_each_safe(&nef_tmgi_list, next_tmgi, tmgi)
        remove_tmgi(tmgi);
    ogs_pool_final(&nef_tmgi_pool);
}

nef_tmgi_t *nef_tmgi_find(const cJSON *json)
{
    nef_tmgi_t *tmgi = NULL;

    if (!json) return NULL;

    ogs_list_for_each(&nef_tmgi_list, tmgi)
        if (nef_tmgi_is_equal(tmgi->tmgi, json))
            return tmgi;

    return NULL;
}

bool nef_tmgi_is_equal(const cJSON *a, const cJSON *b)
{
    const char *id_a = nef_json_string(a, "mbsServiceId");
    const char *id_b = nef_json_string(b, "mbsServiceId");

    return id_a && id_b && !ogs_strcasecmp(id_a, id_b) &&
        ogs_sbi_json_is_equal(cJSON_GetObjectItemCaseSensitive(a, "plmnId"),
                cJSON_GetObjectItemCaseSensitive(b, "plmnId"));
}

void nef_tmgi_store(const cJSON *json, const char *af_id,
        const char *mb_smf_id, const char *notification_uri,
        const char *expiration_time)
{
    nef_tmgi_t *tmgi = nef_tmgi_find(json);
    ogs_time_t left;

    ogs_assert(af_id);

    if (!tmgi) {
        ogs_pool_id_calloc(&nef_tmgi_pool, &tmgi);
        if (!tmgi) {
            ogs_error("Too many TMGIs [%d]", (int)ogs_app()->pool.sess);
            return;
        }
        tmgi->tmgi = cJSON_Duplicate(json, true);
        tmgi->t_expiry = ogs_timer_add(ogs_app()->timer_mgr,
                timer_expired, OGS_UINT_TO_POINTER(tmgi->id));
        ogs_assert(tmgi->tmgi && tmgi->t_expiry);
        ogs_list_add(&nef_tmgi_list, tmgi);
    }

    if (!tmgi->af_id || strcmp(tmgi->af_id, af_id) != 0) {
        ogs_free(tmgi->af_id);
        tmgi->af_id = ogs_strdup(af_id);
    }
    if (mb_smf_id && (!tmgi->mb_smf_id ||
                strcmp(tmgi->mb_smf_id, mb_smf_id) != 0)) {
        ogs_free(tmgi->mb_smf_id);
        tmgi->mb_smf_id = ogs_strdup(mb_smf_id);
    }
    if (notification_uri) {
        ogs_free(tmgi->notification_uri);
        tmgi->notification_uri = ogs_strdup(notification_uri);
    }

    if (expiration_time && ogs_sbi_time_from_string(
                &tmgi->expiration_time, (char *)expiration_time)) {
        left = tmgi->expiration_time - ogs_time_now();
        ogs_timer_start(tmgi->t_expiry, ogs_max(left, 1));
    }
}

void nef_tmgi_forget(const cJSON *json)
{
    nef_tmgi_t *tmgi = nef_tmgi_find(json);

    if (tmgi)
        remove_tmgi(tmgi);
}

static void remove_tmgi(nef_tmgi_t *tmgi)
{
    ogs_list_remove(&nef_tmgi_list, tmgi);
    ogs_timer_delete(tmgi->t_expiry);
    cJSON_Delete(tmgi->tmgi);
    ogs_free(tmgi->af_id);
    ogs_free(tmgi->mb_smf_id);
    ogs_free(tmgi->notification_uri);
    ogs_pool_id_free(&nef_tmgi_pool, tmgi);
}

static void timer_expired(void *data)
{
    nef_event_send_timer(notify_expiry, OGS_POINTER_TO_UINT(data));
}

/*
 * The TMGIs of a request expire together: one notification has all the ones of the URI whose time has come.
 *
 * TS 29.522 V19.8.0 clause 4.4.29.2.4: “In order to notify an AF of timer expiry for previously allocated MBS TMGI(s), the NEF shall send a Nnef_MBSTMGI_ExpiryNotify request message to the AF using the HTTP POST method with the request body including the ExpiryNotif data structure that shall contain:”
 */
static void notify_expiry(ogs_pool_id_t id)
{
    nef_tmgi_t *expired = ogs_pool_find_by_id(&nef_tmgi_pool, id);
    nef_tmgi_t *tmgi = NULL, *next_tmgi = NULL;
    ogs_time_t time;
    char *uri = NULL;
    cJSON *body = NULL, *tmgis = NULL;

    /* it may have been deallocated meanwhile */
    if (!expired)
        return;
    /* or refreshed, or the clock went back, which the timer does not follow */
    if (expired->expiration_time > ogs_time_now()) {
        ogs_timer_start(expired->t_expiry,
                expired->expiration_time - ogs_time_now());
        return;
    }

    if (!expired->notification_uri) {
        remove_tmgi(expired);
        return;
    }

    time = expired->expiration_time;
    uri = ogs_strdup(expired->notification_uri);
    body = cJSON_CreateObject();
    tmgis = cJSON_AddArrayToObject(body, "tmgis");

    ogs_list_for_each_safe(&nef_tmgi_list, next_tmgi, tmgi) {
        if (tmgi->expiration_time > time || !tmgi->notification_uri ||
            strcmp(tmgi->notification_uri, uri) != 0)
            continue;
        cJSON_AddItemToArray(tmgis, cJSON_Duplicate(tmgi->tmgi, true));
        remove_tmgi(tmgi);
    }

    nef_notify(uri, body);
    ogs_free(uri);
}
