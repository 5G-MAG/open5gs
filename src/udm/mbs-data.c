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
#include "sbi-path.h"

/* The key of the profiles that is for all the groups, or for all the types of data */
#define ALL "ALL"

typedef enum {
    AUTHORIZE = 1,  /* the UDR is asked who may provision the UE or the group */
    EXECUTE,        /* the UDR is asked to do what the consumer wants */
    READ,           /* the MBS subscription data of a UE that has subscribers is read again */
    TRANSLATE,      /* the UDR is asked for the other identities of a UE or of a group */
} step_e;

/* A dialogue with the UDR, that ends when the answer comes, when there is no UDR, or when the timer expires */
typedef struct mbs_request_s {
    ogs_lnode_t lnode;
    ogs_sbi_object_t sbi;
    ogs_pool_id_t id;
    ogs_timer_t *timer;
    step_e step;

    /* what a consumer of the Nudm_ParameterProvision asks */
    ogs_pool_id_t stream_id;
    char *method;
    bool is_group;          /* mbs-group-membership or group-identifiers, otherwise pp-data or id-translation-result */
    bool is_internal;       /* the group to translate has its Internal Group ID */
    bool with_members;      /* the consumer asks for the UEs of the group to translate */
    char *target;           /* the UE or the external group */
    char *af_id;            /* who provisions, if it is given */
    char *mtc_provider;
    cJSON *body;            /* for the UDR: a MulticastMbsGroupMemb or an array of PatchItem */
    cJSON *report;          /* of what was discarded: the consumer takes it */

    /* the UE whose data is read */
    ogs_pool_id_t udm_ue_id;
    bool changed;           /* the data may have changed: the subscribers are notified even if what they have is not known */
    bool again;             /* it may have changed after this reading was asked for */
} mbs_request_t;

static OGS_LIST(request_list);
static ogs_pool_id_t request_seq;

static struct {
    char mcc[3 + 1];     /* empty without the section */
    char mnc[3 + 1];
    uint32_t group_service_id;
} mbs_group;

/* === Configuration === */

static bool is_digits(const char *text, size_t min, size_t max)
{
    size_t len = text ? strlen(text) : 0;

    return len >= min && len <= max && strspn(text, "0123456789") == len;
}

int udm_mbs_parse_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t iter, plmn_iter;

    ogs_assert(parent);
    memset(&mbs_group, 0, sizeof(mbs_group));
    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter);

        ogs_assert(key);
        if (!strcmp(key, "plmn_id")) {
            ogs_yaml_iter_recurse(&iter, &plmn_iter);
            while (ogs_yaml_iter_next(&plmn_iter)) {
                const char *plmn_key = ogs_yaml_iter_key(&plmn_iter), *value = ogs_yaml_iter_value(&plmn_iter);

                ogs_assert(plmn_key);
                if (!strcmp(plmn_key, "mcc") && is_digits(value, 3, 3)) {
                    ogs_cpystrn(mbs_group.mcc, value, sizeof(mbs_group.mcc));
                } else if (!strcmp(plmn_key, "mnc") && is_digits(value, 2, 3)) {
                    ogs_cpystrn(mbs_group.mnc, value, sizeof(mbs_group.mnc));
                } else {
                    ogs_error("udm.mbs_group.plmn_id: `%s: %s` is not valid", plmn_key, value ? value : "");
                    return OGS_ERROR;
                }
            }
        } else if (!strcmp(key, "group_service_id")) {
            const char *value = ogs_yaml_iter_value(&iter);

            if (!is_digits(value, 1, 10) || strtoull(value, NULL, 10) > UINT32_MAX) {
                ogs_error("udm.mbs_group.group_service_id: `%s` is not a number of 4 octets", value ? value : "");
                return OGS_ERROR;
            }
            mbs_group.group_service_id = strtoull(value, NULL, 10);
        } else {
            ogs_error("udm.mbs_group: unknown key `%s`", key);
            return OGS_ERROR;
        }
    }
    if (!*mbs_group.mcc || !*mbs_group.mnc) {
        ogs_error("udm.mbs_group: no plmn_id");
        return OGS_ERROR;
    }
    return OGS_OK;
}

/* === Answers === */

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, int status, const char *cause, const char *detail)
{
    ogs_warn("Parameter provisioning is rejected [%d:%s] %s", status, cause ? cause : "", detail);
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, recvmsg, "Parameter provisioning is not accepted", detail, cause));
}

/* === Requests to the UDR === */

static mbs_request_t *request_find(ogs_pool_id_t id)
{
    mbs_request_t *req = NULL;

    ogs_list_for_each(&request_list, req)
        if (req->id == id)
            return req;
    return NULL;
}

static void request_timer_expire(void *data)
{
    udm_event_t *e = udm_event_new(UDM_EVENT_MBS_CLIENT_TIMEOUT);

    ogs_assert(e);
    e->mbs_client_id = OGS_POINTER_TO_UINT(data);
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK)
        ogs_event_free(e);
}

static mbs_request_t *request_add(step_e step)
{
    mbs_request_t *req = ogs_calloc(1, sizeof(*req));

    ogs_assert(req);
    req->sbi.type = OGS_SBI_OBJ_MBS_DATA_TYPE;
    if (++request_seq > OGS_MAX_POOL_ID)
        request_seq = OGS_MIN_POOL_ID;
    req->id = request_seq;
    req->step = step;
    req->timer = ogs_timer_add(ogs_app()->timer_mgr, request_timer_expire, OGS_UINT_TO_POINTER(req->id));
    ogs_assert(req->timer);
    ogs_list_add(&request_list, req);
    return req;
}

static void request_free(mbs_request_t *req)
{
    char **strings[] = { &req->method, &req->target, &req->af_id, &req->mtc_provider };
    int i;

    ogs_list_remove(&request_list, req);
    ogs_timer_delete(req->timer);
    ogs_sbi_object_free(&req->sbi);
    for (i = 0; i < (int)OGS_ARRAY_SIZE(strings); i++)
        if (*strings[i])
            ogs_free(*strings[i]);
    cJSON_Delete(req->body);
    cJSON_Delete(req->report);
    ogs_free(req);
}

static ogs_sbi_request_t *build_nudr(void *context, void *data)
{
    mbs_request_t *req = context;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;
    udm_ue_t *udm_ue;
    char *text;
    bool is_group_profile = req->step == AUTHORIZE && ogs_sbi_is_ext_group_id(req->target);

    memset(&message, 0, sizeof(message));
    message.h.method = req->step == EXECUTE ? req->method : (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = (char *)OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_SUBSCRIPTION_DATA;
    if (is_group_profile || (req->step == EXECUTE && req->is_group)) {
        message.h.resource.component[1] = (char *)OGS_SBI_RESOURCE_NAME_GROUP_DATA;
        message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_MBS_GROUP_MEMBERSHIP;
        message.h.resource.component[3] = is_group_profile ? (char *)OGS_SBI_RESOURCE_NAME_PP_PROFILE_DATA : req->target;
    } else if (req->step == READ) {
        udm_ue = udm_ue_find_by_id(req->udm_ue_id);
        ogs_assert(udm_ue);
        message.h.resource.component[1] = udm_ue->supi;
        message.h.resource.component[2] = (char *)OGS_SBI_RESOURCE_NAME_5MBS_DATA;
    } else if (req->step == TRANSLATE) {
        message.h.resource.component[1] = req->is_group ? (char *)OGS_SBI_RESOURCE_NAME_GROUP_DATA : req->target;
        message.h.resource.component[2] =
            (char *)(req->is_group ? OGS_SBI_RESOURCE_NAME_GROUP_IDENTIFIERS : OGS_SBI_RESOURCE_NAME_IDENTITY_DATA);
    } else {
        message.h.resource.component[1] = req->target;
        message.h.resource.component[2] =
            (char *)(req->step == AUTHORIZE ? OGS_SBI_RESOURCE_NAME_PP_PROFILE_DATA : OGS_SBI_RESOURCE_NAME_PP_DATA);
    }
    message.http.accept = (char *)(OGS_SBI_CONTENT_JSON_TYPE "," OGS_SBI_CONTENT_PROBLEM_TYPE);
    request = ogs_sbi_build_request(&message);
    if (!request)
        return NULL;

    if (is_group_profile)
        ogs_sbi_header_set(request->http.params, "ext-group-ids", req->target);
    if (req->step == TRANSLATE && req->is_group) {
        ogs_sbi_header_set(request->http.params, req->is_internal ? "int-group-id" : "ext-group-id", req->target);
        if (req->with_members)
            ogs_sbi_header_set(request->http.params, "ue-id-ind", "true");
    }
    if (req->step == EXECUTE && req->body) {
        text = cJSON_PrintUnformatted(req->body);
        ogs_assert(text);
        ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE,
                cJSON_IsArray(req->body) ? OGS_SBI_CONTENT_PATCH_TYPE : OGS_SBI_CONTENT_JSON_TYPE);
        request->http.content = ogs_strdup(text);
        ogs_assert(request->http.content);
        request->http.content_length = strlen(text);
        cJSON_free(text);
    }
    return request;
}

/* False if the request cannot be sent: there will be no answer. A transport failure gives no event, hence the timer. */
static bool request_send(mbs_request_t *req)
{
    ogs_sbi_xact_t *xact = ogs_sbi_xact_add(req->id, &req->sbi, OpenAPI_service_name_nudr_dr, NULL, build_nudr, req, NULL);

    if (!xact) {
        ogs_error("ogs_sbi_xact_add() failed");
        return false;
    }
    if (ogs_sbi_discover_and_send(xact) != OGS_OK) {
        ogs_error("ogs_sbi_discover_and_send() failed");
        ogs_sbi_xact_remove(xact);
        return false;
    }
    ogs_timer_start(req->timer, ogs_local_conf()->time.message.sbi.client_wait_duration);
    return true;
}

/* === Notifications of the changes of the MBS subscription data (TS 29.503 V19.7.0 clause 5.2.2.5.2) === */

typedef struct {
    char *subscription_id;
    bool redirected;
} notification_t;

static void notification_send(udm_sdm_subscription_t *subscription, const char *uri, cJSON *changes, bool redirected);

static void notification_free(notification_t *notification)
{
    ogs_free(notification->subscription_id);
    ogs_free(notification);
}

static cJSON *change_create(const char *op, const char *path, const cJSON *before, const cJSON *after)
{
    cJSON *change = cJSON_CreateObject();

    ogs_assert(change);
    cJSON_AddStringToObject(change, "op", op);
    cJSON_AddStringToObject(change, "path", path);
    if (before)
        cJSON_AddItemToObject(change, "origValue", cJSON_Duplicate(before, 1));
    if (after)
        cJSON_AddItemToObject(change, "newValue", cJSON_Duplicate(after, 1));
    return change;
}

/* The ChangeItems from what the subscriber has, NULL if it is not known; an array is always given complete */
static cJSON *changes_create(const cJSON *before, const cJSON *after)
{
    static const char *const members[] = { "mbsAllowed", "mbsSessionIdList", "ueMbsAssistanceInfo" };
    cJSON *changes = cJSON_CreateArray();
    int i;

    ogs_assert(changes);
    if (!before) {
        cJSON_AddItemToArray(changes, change_create("REPLACE", "", NULL, after));
        return changes;
    }
    for (i = 0; i < (int)OGS_ARRAY_SIZE(members); i++) {
        const cJSON *x = ogs_sbi_json_get(before, members[i]), *y = ogs_sbi_json_get(after, members[i]);
        char path[32];

        if ((!x && !y) || (x && y && ogs_sbi_json_is_equal(x, y)))
            continue;
        ogs_snprintf(path, sizeof(path), "/%s", members[i]);
        cJSON_AddItemToArray(changes, change_create(!x ? "ADD" : y ? "REPLACE" : "REMOVE", path, x, y));
    }
    return changes;
}

static int notification_cb(int status, ogs_sbi_response_t *response, void *data)
{
    notification_t *notification = data;
    udm_sdm_subscription_t *subscription = udm_sdm_subscription_find_by_id(notification->subscription_id);
    int http_status = status == OGS_OK && response ? response->status : 0;

    if (subscription && http_status == OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        /* TS 29.503 V19.7.0 table 6.1.5.2-3, CONTEXT_NOT_FOUND: the consumer does not have the UE any more */
        ogs_warn("[%s] The subscriber does not know the subscription [%s]: it is removed", subscription->udm_ue->supi, subscription->id);
        udm_sdm_subscription_remove(subscription);
    } else if (subscription && http_status != OGS_SBI_HTTP_STATUS_NO_CONTENT && http_status != OGS_SBI_HTTP_STATUS_OK) {
        const char *location = response ? ogs_sbi_header_get(response->http.headers, "Location") : NULL;

        /* what the subscriber has is not known: the next notification has the whole representation */
        cJSON_Delete(subscription->mbs_data);
        subscription->mbs_data = NULL;
        if ((http_status == OGS_SBI_HTTP_STATUS_TEMPORARY_REDIRECT || http_status == OGS_SBI_HTTP_STATUS_PERMANENT_REDIRECT) &&
            location && !notification->redirected && subscription->udm_ue->mbs_data) {
            subscription->mbs_data = cJSON_Duplicate(subscription->udm_ue->mbs_data, 1);
            notification_send(subscription, location, changes_create(NULL, subscription->mbs_data), true);
        } else {
            ogs_error("[%s] The subscriber [%s] did not take the change of the MBS subscription data [%d]",
                    subscription->udm_ue->supi, subscription->id, http_status);
        }
    }
    if (response)
        ogs_sbi_response_free(response);
    notification_free(notification);
    return OGS_OK;
}

/* A ModificationNotification; the changes are deleted */
static void notification_send(udm_sdm_subscription_t *subscription, const char *uri, cJSON *changes, bool redirected)
{
    ogs_sbi_client_t *client = ogs_sbi_client_from_uri(uri);
    cJSON *body = cJSON_CreateObject(), *item = cJSON_CreateObject();
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request;
    notification_t *notification;
    char *text;

    ogs_assert(body && item);
    cJSON_AddStringToObject(item, "resourceId", subscription->mbs_resource_uri);
    cJSON_AddItemToObject(item, "changes", changes);
    cJSON_AddItemToArray(cJSON_AddArrayToObject(body, "notifyItems"), item);
    cJSON_AddStringToObject(body, "subscriptionId", subscription->id);

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_POST;
    message.h.uri = (char *)uri;
    request = client ? ogs_sbi_build_request(&message) : NULL;
    if (!request) {
        cJSON_Delete(subscription->mbs_data);
        subscription->mbs_data = NULL;
        cJSON_Delete(body);
        return;
    }
    text = cJSON_PrintUnformatted(body);
    ogs_assert(text);
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    request->http.content = ogs_strdup(text);
    ogs_assert(request->http.content);
    request->http.content_length = strlen(text);
    cJSON_free(text);
    cJSON_Delete(body);

    notification = ogs_calloc(1, sizeof(*notification));
    ogs_assert(notification);
    notification->subscription_id = ogs_strdup(subscription->id);
    ogs_assert(notification->subscription_id);
    notification->redirected = redirected;
    if (!ogs_sbi_send_request_to_client(client, notification_cb, request, notification)) {
        cJSON_Delete(subscription->mbs_data);
        subscription->mbs_data = NULL;
        notification_free(notification);
    }
    ogs_sbi_request_free(request);
}

/* The data of the UE is this one: the subscribers that have another are notified. The data is taken. */
static void data_learned(udm_ue_t *udm_ue, cJSON *data, bool changed)
{
    udm_sdm_subscription_t *subscription = NULL;

    cJSON_Delete(udm_ue->mbs_data);
    udm_ue->mbs_data = data;
    ogs_list_for_each(&udm_ue->sdm_subscription_list, subscription) {
        cJSON *changes, *before = subscription->mbs_data;

        if (!subscription->mbs_resource_uri)
            continue;
        subscription->mbs_data = cJSON_Duplicate(data, 1);
        ogs_assert(subscription->mbs_data);
        if (before || changed) {
            changes = changes_create(before, data);
            if (cJSON_GetArraySize(changes)) {
                ogs_info("[%s] The MBS subscription data changed: the subscriber [%s] is notified", udm_ue->supi, subscription->id);
                notification_send(subscription, subscription->data_change_callback_uri, changes, false);
            } else {
                cJSON_Delete(changes);
            }
        }
        cJSON_Delete(before);
    }
}

static void read_again(udm_ue_t *udm_ue, bool changed)
{
    mbs_request_t *req = NULL;

    ogs_list_for_each(&request_list, req) {
        if (req->step == READ && req->udm_ue_id == udm_ue->id) {
            req->again = true;
            req->changed = req->changed || changed;
            return;
        }
    }
    req = request_add(READ);
    req->udm_ue_id = udm_ue->id;
    req->changed = changed;
    if (!request_send(req)) {
        ogs_error("[%s] The MBS subscription data cannot be read", udm_ue->supi);
        request_free(req);
    }
}

/*
 * What was provisioned can be for any UE: those whose data has a subscriber are read.
 *
 * [Not implemented] Jaime (UPV): the subscription of the UDM to the changes of the UDR. What another UDM or the operator changes is notified
 * when the data is next read; a core with one UDM does not need more.
 */
static void read_subscribed(void)
{
    udm_ue_t *udm_ue = NULL;
    udm_sdm_subscription_t *subscription = NULL;

    ogs_list_for_each(&udm_self()->udm_ue_list, udm_ue) {
        ogs_list_for_each(&udm_ue->sdm_subscription_list, subscription) {
            if (subscription->mbs_resource_uri) {
                read_again(udm_ue, true);
                break;
            }
        }
    }
}

static void read_done(mbs_request_t *req, int status, const char *content)
{
    udm_ue_t *udm_ue = udm_ue_find_by_id(req->udm_ue_id);
    cJSON *data = status == OGS_SBI_HTTP_STATUS_OK && content ? cJSON_Parse(content) : NULL;
    bool changed = req->changed, again = req->again;

    /* the data of a subscriber that is not there any more */
    if (status == OGS_SBI_HTTP_STATUS_NOT_FOUND)
        data = cJSON_CreateObject();
    request_free(req);
    if (!udm_ue) {
        cJSON_Delete(data);
        return;
    }
    if (cJSON_IsObject(data)) {
        data_learned(udm_ue, data, changed);
    } else {
        ogs_error("[%s] The MBS subscription data was not read [%d]", udm_ue->supi, status);
        cJSON_Delete(data);
    }
    if (again)
        read_again(udm_ue, false);
}

void udm_mbs_data_read(udm_ue_t *udm_ue, OpenAPI_mbs_subscription_data_t *MbsSubscriptionData)
{
    cJSON *data;

    ogs_assert(udm_ue);
    ogs_assert(MbsSubscriptionData);
    data = OpenAPI_mbs_subscription_data_convertToJSON(MbsSubscriptionData);
    ogs_assert(data);
    data_learned(udm_ue, data, false);
}

void udm_mbs_data_subscribed(udm_sdm_subscription_t *subscription, OpenAPI_list_t *monitored_resource_uris)
{
    OpenAPI_lnode_t *node = NULL;

    ogs_assert(subscription);
    OpenAPI_list_for_each(monitored_resource_uris, node) {
        const char *uri = node->data, *resource = uri ? strrchr(uri, '/') : NULL;

        if (resource && !strcmp(resource + 1, OGS_SBI_RESOURCE_NAME_5MBS_DATA)) {
            subscription->mbs_resource_uri = ogs_strdup(uri);
            ogs_assert(subscription->mbs_resource_uri);
            break;
        }
    }
    if (!subscription->mbs_resource_uri)
        return;
    /* the consumer reads the data before it subscribes */
    if (subscription->udm_ue->mbs_data)
        subscription->mbs_data = cJSON_Duplicate(subscription->udm_ue->mbs_data, 1);
    else
        read_again(subscription->udm_ue, false);
}

/* === Nudm_ParameterProvision === */

static void provision_fail(mbs_request_t *req, int status, const char *cause, const char *detail)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(req->stream_id);

    if (stream)
        send_error(stream, NULL, status, cause, detail);
    request_free(req);
}

static void provision_send(mbs_request_t *req, step_e step)
{
    req->step = step;
    if (!request_send(req))
        provision_fail(req, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "The UDR cannot be reached");
}

/* One of the entries of a list of who is allowed has the identity */
static bool is_allowed(const cJSON *allowed, const char *member, const char *identity)
{
    const cJSON *item = NULL;

    cJSON_ArrayForEach(item, allowed) {
        const char *value = ogs_sbi_json_get_string(item, member);

        if (value && !strcmp(value, identity))
            return true;
    }
    return false;
}

/*
 * TS 29.505 V19.6.0 clauses 5.4.2.33 and 5.2.57: without the list everybody is allowed. None of the types of data of table 5.4.3.10-1 is that
 * of the MBS parameters, so that for a UE only the entry for all of them counts.
 */
static void provision_authorize(mbs_request_t *req, const char *content)
{
    cJSON *profile = content ? cJSON_Parse(content) : NULL;
    bool is_group = ogs_sbi_is_ext_group_id(req->target);
    const cJSON *lists = ogs_sbi_json_get(profile, is_group ? "allowedMbsInfos" : "allowedMtcProviders");
    const cJSON *own = is_group ? ogs_sbi_json_get(lists, req->target) : NULL, *all = ogs_sbi_json_get(lists, ALL);
    bool af_allowed = !req->af_id || is_allowed(own, "afId", req->af_id) || is_allowed(all, "afId", req->af_id);
    bool mtc_allowed = is_group || !req->mtc_provider || is_allowed(all, "mtcProviderInformation", req->mtc_provider);
    bool valid = cJSON_IsObject(profile), restricted = lists != NULL;

    cJSON_Delete(profile);
    if (!valid)
        provision_fail(req, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "SYSTEM_FAILURE", "The UDR gives no provisioning profile");
    else if (restricted && !af_allowed)
        provision_fail(req, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF_NOT_ALLOWED", req->af_id);
    else if (restricted && !mtc_allowed)
        provision_fail(req, OGS_SBI_HTTP_STATUS_FORBIDDEN, "MTC_PROVIDER_NOT_ALLOWED", req->mtc_provider);
    else
        provision_send(req, EXECUTE);
}

/* The UDR did it */
static void provision_done(mbs_request_t *req, const char *content)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(req->stream_id);
    bool is_get = !strcmp(req->method, OGS_SBI_HTTP_METHOD_GET);
    cJSON *body = NULL;
    int status = OGS_SBI_HTTP_STATUS_NO_CONTENT;

    if (is_get) {
        status = OGS_SBI_HTTP_STATUS_OK;
        body = content ? cJSON_Parse(content) : NULL;
        /* TS 29.503 V19.7.0 table 6.5.6.2.23-1: it is only for the Nudr */
        cJSON_DeleteItemFromObjectCaseSensitive(body, "internalGroupIdentifier");
    } else if (!strcmp(req->method, OGS_SBI_HTTP_METHOD_PUT)) {
        status = OGS_SBI_HTTP_STATUS_CREATED;
    } else if (req->report) {
        status = OGS_SBI_HTTP_STATUS_OK;
        body = cJSON_CreateObject();
        ogs_assert(body);
        cJSON_AddItemToObject(body, "report", cJSON_Duplicate(req->report, 1));
    }
    if (is_get && !body) {
        provision_fail(req, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "SYSTEM_FAILURE", "The UDR gives no data");
        return;
    }
    if (stream)
        ogs_assert(true == ogs_sbi_server_send_json(stream, status, OGS_SBI_CONTENT_JSON_TYPE, NULL, body));
    cJSON_Delete(body);
    request_free(req);
    if (!is_get)
        read_subscribed();
}

static void provision_handle_udr(mbs_request_t *req, int status, const char *content)
{
    bool is_put = !strcmp(req->method, OGS_SBI_HTTP_METHOD_PUT);
    cJSON *problem;
    char *detail = NULL;

    if (status >= 200 && status < 300) {
        if (req->step == AUTHORIZE)
            provision_authorize(req, content);
        else
            provision_done(req, content);
        return;
    }
    problem = content ? cJSON_Parse(content) : NULL;
    if (ogs_sbi_json_get_string(problem, "detail"))
        detail = ogs_strdup(ogs_sbi_json_get_string(problem, "detail"));
    cJSON_Delete(problem);
    switch (status) {
    case 0:
        provision_fail(req, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, "No answer from the UDR");
        break;
    case OGS_SBI_HTTP_STATUS_BAD_REQUEST:
        provision_fail(req, status, "INVALID_MSG_FORMAT", detail ? detail : "The data is not valid");
        break;
    case OGS_SBI_HTTP_STATUS_FORBIDDEN:
        provision_fail(req, status, is_put ? "CREATION_NOT_ALLOWED" : "MODIFICATION_NOT_ALLOWED", detail ? detail : "The UDR does not allow it");
        break;
    case OGS_SBI_HTTP_STATUS_NOT_FOUND:
        /* TS 29.503 V19.7.0 table 6.5.3.2.3.1-3 has only USER_NOT_FOUND for the pp-data, that can be those of a group */
        provision_fail(req, status, req->is_group ? "GROUP_IDENTIFIER_NOT_FOUND" : "USER_NOT_FOUND", req->target);
        break;
    default:
        provision_fail(req, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "SYSTEM_FAILURE", detail ? detail : "The UDR does not do it");
        break;
    }
    if (detail)
        ogs_free(detail);
}

/*
 * TS 23.247 V19.3.0 clause 7.2.9: “the UDM shall assign a unique Internal Group ID for the multicast MBS group”. It has the group service
 * identifier, the PLMN, and a local group ID of 10 octets (TS 23.003 V19.9.0 clause 19.9).
 * [Implementation-defined] Jaime (UPV): the local group ID is random, so that several UDMs do not have to agree.
 */
static char *internal_group_id(void)
{
    uint8_t local[10];
    char hex[2 * sizeof(local) + 1];

    ogs_random(local, sizeof(local));
    ogs_hex_to_ascii(local, sizeof(local), hex, sizeof(hex));
    return ogs_msprintf("%08x-%s-%s-%s", mbs_group.group_service_id, mbs_group.mcc, mbs_group.mnc, hex);
}

static void add_patch(cJSON *items, const char *name, const cJSON *value)
{
    cJSON *item = cJSON_CreateObject();
    char *path = ogs_msprintf("/%s", name);

    ogs_assert(item && path);
    cJSON_AddStringToObject(item, "op", "add");
    cJSON_AddStringToObject(item, "path", path);
    cJSON_AddItemToObject(item, "value", cJSON_Duplicate(value, 1));
    cJSON_AddItemToArray(items, item);
    ogs_free(path);
}

/*
 * The PatchItems for the UDR of the members of a JSON Merge Patch that are known; NULL if the request is answered. The others are discarded:
 * their report is given to a consumer that takes it, otherwise nothing is done.
 *
 * [Not implemented] Jaime (UPV): of the PpData, only the MBS parameters: nothing in the core uses the others, and to store them would tell the
 * consumer that they have an effect.
 */
static cJSON *patch_create(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request, const cJSON *body, bool is_group,
        cJSON **report)
{
    static const char *const known[2][2] = { { "5mbsAuthorizationInfo", "mbsAssistanceInfo" }, { "multicastGroupMemb", "afInstanceId" } };
    const char *features = ogs_sbi_header_get(request->http.params, "supported-features");
    const cJSON *member = NULL;
    cJSON *items = cJSON_CreateArray(), *discarded = cJSON_CreateArray();
    uint64_t low = 0, high = 0;

    ogs_assert(items && discarded);
    if (features)
        ogs_sbi_features_from_string(features, &low, &high);
    cJSON_ArrayForEach(member, body) {
        if (!strcmp(member->string, known[is_group][0]) || !strcmp(member->string, known[is_group][1])) {
            add_patch(items, member->string, member);
        } else if (strcmp(member->string, "supportedFeatures")) {
            cJSON *item = cJSON_CreateObject();
            char *path = ogs_msprintf("/%s", member->string);

            ogs_assert(item && path);
            cJSON_AddStringToObject(item, "path", path);
            cJSON_AddStringToObject(item, "reason", "The UDM does not provision the attribute");
            cJSON_AddItemToArray(discarded, item);
            ogs_free(path);
        }
    }
    if (!cJSON_GetArraySize(discarded)) {
        cJSON_Delete(discarded);
        discarded = NULL;
    }
    if (cJSON_GetArraySize(items) && (!discarded || OGS_SBI_FEATURES_IS_SET(low, OGS_SBI_NUDM_PP_PATCH_REPORT))) {
        *report = discarded;
        return items;
    }
    if (discarded)
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_FORBIDDEN, "MODIFICATION_NOT_ALLOWED",
                ogs_sbi_json_get_string(cJSON_GetArrayItem(discarded, 0), "path"));
    else
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MSG_FORMAT", "There is nothing to modify");
    cJSON_Delete(items);
    cJSON_Delete(discarded);
    return NULL;
}

/* The body for the UDR of a PUT or a PATCH; NULL if the request is answered */
static cJSON *provision_body(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request, bool is_group,
        cJSON **report, char **af_id)
{
    cJSON *body = request->http.content ? cJSON_Parse(request->http.content) : NULL, *result = NULL;
    const char *af_instance = ogs_sbi_json_get_string(body, "afInstanceId");
    bool is_put = !strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_PUT);

    if (!cJSON_IsObject(body) || (is_group && !cJSON_IsArray(ogs_sbi_json_get(body, "multicastGroupMemb"))) ||
        (is_group && ogs_sbi_json_get(body, "afInstanceId") && !af_instance)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "INVALID_MSG_FORMAT", "The body is not a valid one");
    } else if (is_put && !*mbs_group.mcc) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_FORBIDDEN, "CREATION_NOT_ALLOWED", "There is no PLMN for the Internal Group ID");
    } else if (is_put) {
        char *id = internal_group_id();

        ogs_assert(id);
        result = cJSON_CreateObject();
        ogs_assert(result);
        cJSON_AddItemToObject(result, "multicastGroupMemb", cJSON_Duplicate(ogs_sbi_json_get(body, "multicastGroupMemb"), 1));
        if (af_instance)
            cJSON_AddStringToObject(result, "afInstanceId", af_instance);
        cJSON_AddStringToObject(result, "internalGroupIdentifier", id);
        ogs_free(id);
    } else {
        result = patch_create(stream, recvmsg, request, body, is_group, report);
    }
    if (result && is_group && af_instance)
        *af_id = ogs_strdup(af_instance);
    cJSON_Delete(body);
    return result;
}

static char *query_dup(ogs_sbi_request_t *request, const char *name)
{
    const char *value = ogs_sbi_header_get(request->http.params, name);

    return value ? ogs_strdup(value) : NULL;
}

void udm_mbs_provision_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    const char *const *component;
    const char *target, *method;
    bool is_group, has_body;
    cJSON *body = NULL, *report = NULL;
    char *af_id = NULL;
    mbs_request_t *req;

    ogs_assert(stream);
    ogs_assert(recvmsg);
    ogs_assert(request);
    component = (const char *const *)recvmsg->h.resource.component;
    method = recvmsg->h.method;

    is_group = component[0] && !strcmp(component[0], OGS_SBI_RESOURCE_NAME_MBS_GROUP_MEMBERSHIP);
    target = component[is_group ? 1 : 0];
    if (!target || (is_group ? component[2] != NULL : !component[1] || component[2] || strcmp(component[1], OGS_SBI_RESOURCE_NAME_PP_DATA))) {
        /* [Not implemented] Jaime (UPV): the 5G VN groups and the parameters per AF (pp-data-store), that have no MBS data */
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "RESOURCE_URI_STRUCTURE_NOT_FOUND", "There is no such resource");
        return;
    }
    has_body = !strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) || (is_group && !strcmp(method, OGS_SBI_HTTP_METHOD_PUT));
    if (!has_body && strcmp(method, OGS_SBI_HTTP_METHOD_GET) && !(is_group && !strcmp(method, OGS_SBI_HTTP_METHOD_DELETE))) {
        ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, is_group ? "DELETE, GET, PATCH, PUT" : "GET, PATCH"));
        return;
    }
    if (is_group && !ogs_sbi_is_ext_group_id(target)) {
        send_error(stream, recvmsg, OGS_SBI_HTTP_STATUS_NOT_FOUND, "GROUP_IDENTIFIER_NOT_FOUND", "It is not an external group ID");
        return;
    }
    if (has_body) {
        body = provision_body(stream, recvmsg, request, is_group, &report, &af_id);
        if (!body)
            return;
    }

    req = request_add(EXECUTE);
    req->stream_id = ogs_sbi_id_from_stream(stream);
    req->method = ogs_strdup(method);
    req->target = ogs_strdup(target);
    ogs_assert(req->method && req->target);
    req->is_group = is_group;
    req->body = body;
    req->report = report;
    req->af_id = is_group ? (af_id ? af_id : query_dup(request, "af-id")) : query_dup(request, "af-instance-id");
    req->mtc_provider = is_group ? NULL : query_dup(request, "mtc-provider-information");
    provision_send(req, req->af_id || req->mtc_provider ? AUTHORIZE : EXECUTE);
}

/* === Identities of the UEs and of the groups === */

bool udm_identity_is_resource(const ogs_sbi_message_t *recvmsg)
{
    const char *const *component;

    ogs_assert(recvmsg);
    component = (const char *const *)recvmsg->h.resource.component;
    if (!component[0] || !component[1])
        return false;
    return !strcmp(component[1], OGS_SBI_RESOURCE_NAME_ID_TRANSLATION_RESULT) ||
        (!strcmp(component[0], OGS_SBI_RESOURCE_NAME_GROUP_DATA) && !strcmp(component[1], OGS_SBI_RESOURCE_NAME_GROUP_IDENTIFIERS));
}

/* The answer and the end of the request; the body is deleted */
static void translate_end(mbs_request_t *req, int status, const char *cause, cJSON *body)
{
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(req->stream_id);

    if (body) {
        if (stream)
            ogs_assert(true == ogs_sbi_server_send_json(stream, status, OGS_SBI_CONTENT_JSON_TYPE, NULL, body));
        cJSON_Delete(body);
    } else {
        ogs_warn("[%s] The identity is not translated [%d:%s]", req->target, status, cause ? cause : "");
        if (stream)
            ogs_assert(true == ogs_sbi_server_send_error(stream, status, NULL, "The identity is not translated", req->target, cause));
    }
    request_free(req);
}

/* TS 29.503 V19.7.0 table 6.1.6.2.18-1: from an IdentityData; NULL if there is no SUPI */
static cJSON *translation_result(const char *target, const cJSON *data)
{
    bool is_supi = !strncmp(target, OGS_ID_SUPI_TYPE_IMSI "-", strlen(OGS_ID_SUPI_TYPE_IMSI "-"));
    const cJSON *supi = cJSON_GetArrayItem(ogs_sbi_json_get(data, "supiList"), 0);
    const cJSON *gpsi = cJSON_GetArrayItem(ogs_sbi_json_get(data, "gpsiList"), 0);
    cJSON *result;

    if (is_supi ? !cJSON_IsString(gpsi) : !cJSON_IsString(supi))
        return NULL;
    result = cJSON_CreateObject();
    ogs_assert(result);
    cJSON_AddStringToObject(result, "supi", is_supi ? target : supi->valuestring);
    if (is_supi)
        cJSON_AddStringToObject(result, "gpsi", gpsi->valuestring);
    return result;
}

static void translate_done(mbs_request_t *req, int status, const char *content)
{
    cJSON *data = content ? cJSON_Parse(content) : NULL, *body = NULL;
    const cJSON *allowed = ogs_sbi_json_get(data, "allowedAfIds"), *item = NULL;
    bool is_allowed = !allowed || !req->af_id;

    cJSON_ArrayForEach(item, allowed)
        is_allowed = is_allowed || (cJSON_IsString(item) && !strcmp(item->valuestring, req->af_id));

    if (status == 0) {
        translate_end(req, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL, NULL);
    } else if (status == OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        translate_end(req, status, req->is_group ? "GROUP_IDENTIFIER_NOT_FOUND" : "USER_NOT_FOUND", NULL);
    } else if (status != OGS_SBI_HTTP_STATUS_OK || !cJSON_IsObject(data)) {
        translate_end(req, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "SYSTEM_FAILURE", NULL);
    } else if (!is_allowed) {
        translate_end(req, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF_NOT_ALLOWED", NULL);
    } else {
        if (req->is_group) {
            /* the GroupIdentifiers of the UDR has one attribute more */
            cJSON_DeleteItemFromObjectCaseSensitive(data, "allowedAfIds");
            body = cJSON_Duplicate(data, 1);
        } else {
            body = translation_result(req->target, data);
        }
        translate_end(req, body ? OGS_SBI_HTTP_STATUS_OK : OGS_SBI_HTTP_STATUS_NOT_FOUND, "DATA_NOT_FOUND", body);
    }
    cJSON_Delete(data);
}

/*
 * [Not implemented] Jaime (UPV): the GPSI for an application port or for an MTC provider, and the type of GPSI that is wanted: a consumer that
 * asks for the GPSI of a SUPI gets the first one.
 */
void udm_identity_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request)
{
    const char *external, *internal, *with_members;
    bool is_group;
    mbs_request_t *req;

    ogs_assert(stream);
    ogs_assert(recvmsg);
    ogs_assert(request);

    if (strcmp(recvmsg->h.method, OGS_SBI_HTTP_METHOD_GET)) {
        ogs_assert(true == ogs_sbi_server_send_method_not_allowed(stream, recvmsg, "GET"));
        return;
    }
    is_group = strcmp(recvmsg->h.resource.component[1], OGS_SBI_RESOURCE_NAME_ID_TRANSLATION_RESULT) != 0;
    external = ogs_sbi_header_get(request->http.params, "ext-group-id");
    internal = ogs_sbi_header_get(request->http.params, "int-group-id");
    with_members = ogs_sbi_header_get(request->http.params, "ue-id-ind");
    if (is_group && !external == !internal) {
        ogs_assert(true == ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, recvmsg,
                    "Either ext-group-id or int-group-id is needed", NULL, "MANDATORY_QUERY_PARAM_MISSING"));
        return;
    }
    req = request_add(TRANSLATE);
    req->stream_id = ogs_sbi_id_from_stream(stream);
    req->is_group = is_group;
    req->is_internal = internal != NULL;
    req->with_members = with_members && !strcmp(with_members, "true");
    req->target = ogs_strdup(!is_group ? recvmsg->h.resource.component[0] : external ? external : internal);
    ogs_assert(req->target);
    req->af_id = query_dup(request, "af-id");
    if (!request_send(req))
        translate_done(req, 0, NULL);
}

/* === Events === */

static void request_done(ogs_pool_id_t id, int status, const char *content)
{
    mbs_request_t *req = request_find(id);

    if (!req) {
        ogs_error("The request to the UDR has already been removed");
        return;
    }
    ogs_timer_stop(req->timer);
    ogs_sbi_xact_remove_all(&req->sbi);
    if (req->step == READ)
        read_done(req, status, content);
    else if (req->step == TRANSLATE)
        translate_done(req, status, content);
    else
        provision_handle_udr(req, status, content);
}

void udm_mbs_data_handle_response(ogs_sbi_xact_t *xact, ogs_sbi_message_t *recvmsg, const char *content)
{
    ogs_assert(xact);
    ogs_assert(recvmsg);
    request_done(xact->sbi_object_id, recvmsg->res_status, content);
}

void udm_mbs_data_handle_no_response(ogs_sbi_xact_t *xact)
{
    ogs_assert(xact);
    request_done(xact->sbi_object_id, 0, NULL);
}

void udm_mbs_data_timeout(ogs_pool_id_t id)
{
    mbs_request_t *req = request_find(id);

    /* if it runs, the answer came before this event and the timer is that of the next step */
    if (req && !req->timer->running)
        request_done(id, 0, NULL);
}

void udm_mbs_data_final(void)
{
    mbs_request_t *req = NULL, *next = NULL;

    ogs_list_for_each_safe(&request_list, next, req)
        request_free(req);
    memset(&mbs_group, 0, sizeof(mbs_group));
}
