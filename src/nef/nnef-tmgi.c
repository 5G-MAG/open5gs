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

#include "nnef-tmgi.h"
#include "nnef-session.h"
#include "sbi-path.h"
#include "nnef-area.h"

/* The attributes of an allocation request that the NEF does not serve yet: refused, never ignored */
static const char *const allocate_unserved[] = {
    "requestTestNotification", "websockNotifConfig", NULL
};

static int bad_request(const char *name, const char **detail, const char **cause, const char *why)
{
    *detail = name;
    *cause = why;

    return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
}

/*
 * An allocation request carries afId and tmgiParams, and the MBS service area in the one attribute of its form, internal or
 * external; the test notification and Websocket delivery need features of the API which the NEF does not have.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.2.2.
 */
int nef_tmgi_check_allocate(cJSON *doc, const char **detail, const char **cause)
{
    static const char *const required[] = { "afId", "tmgiParams", NULL };
    const char *missing = NULL;
    int i;

    ogs_assert(detail);
    ogs_assert(cause);
    *detail = NULL;
    *cause = NULL;

    if (!cJSON_IsObject(doc))
        return bad_request("TmgiAllocRequest", detail, cause, "MANDATORY_IE_INCORRECT");
    if ((missing = nef_json_missing_member(doc, required)) != NULL)
        return bad_request(missing, detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(doc, "afId")))
        return bad_request("afId", detail, cause, "MANDATORY_IE_INCORRECT");
    if (!cJSON_IsObject(cJSON_GetObjectItemCaseSensitive(doc, "tmgiParams")))
        return bad_request("tmgiParams", detail, cause, "MANDATORY_IE_INCORRECT");
    if (cJSON_GetObjectItemCaseSensitive(doc, "notificationUri") &&
        !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(doc, "notificationUri")))
        return bad_request("notificationUri", detail, cause, "MANDATORY_IE_INCORRECT");
    if (cJSON_GetObjectItemCaseSensitive(doc, "mbsServiceArea") && cJSON_GetObjectItemCaseSensitive(doc, "extMbsServiceArea"))
        return bad_request("mbsServiceArea", detail, cause, "MANDATORY_IE_INCORRECT");
    if (cJSON_GetObjectItemCaseSensitive(doc, "mbsServiceArea") &&
        nef_area_form(cJSON_GetObjectItemCaseSensitive(doc, "mbsServiceArea")) != NEF_AREA_FORM_INTERNAL)
        return bad_request("mbsServiceArea", detail, cause, "MANDATORY_IE_INCORRECT");
    if (cJSON_GetObjectItemCaseSensitive(doc, "extMbsServiceArea") &&
        nef_area_form(cJSON_GetObjectItemCaseSensitive(doc, "extMbsServiceArea")) != NEF_AREA_FORM_EXTERNAL)
        return bad_request("extMbsServiceArea", detail, cause, "MANDATORY_IE_INCORRECT");

    for (i = 0; allocate_unserved[i]; i++) {
        if (cJSON_GetObjectItemCaseSensitive(doc, allocate_unserved[i])) {
            *detail = allocate_unserved[i];
            return OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED;
        }
    }

    return 0;
}

/*
 * A deallocation request carries afId and the list of the TMGIs to deallocate.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.2.3.
 */
int nef_tmgi_check_deallocate(cJSON *doc, const char **detail, const char **cause)
{
    static const char *const required[] = { "afId", "tmgis", NULL };
    const char *missing = NULL;
    cJSON *tmgis = NULL;

    ogs_assert(detail);
    ogs_assert(cause);
    *detail = NULL;
    *cause = NULL;

    if (!cJSON_IsObject(doc))
        return bad_request("TmgiDeallocRequest", detail, cause, "MANDATORY_IE_INCORRECT");
    if ((missing = nef_json_missing_member(doc, required)) != NULL)
        return bad_request(missing, detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(doc, "afId")))
        return bad_request("afId", detail, cause, "MANDATORY_IE_INCORRECT");
    tmgis = cJSON_GetObjectItemCaseSensitive(doc, "tmgis");
    if (!cJSON_IsArray(tmgis) || cJSON_GetArraySize(tmgis) < 1)
        return bad_request("tmgis", detail, cause, "MANDATORY_IE_INCORRECT");

    return 0;
}

ogs_sbi_request_t *nef_tmgi_build_allocate(nef_res_t *res, void *data)
{
    nef_relay_t relay;

    memset(&relay, 0, sizeof(relay));
    relay.method = OGS_SBI_HTTP_METHOD_POST;
    relay.service_name = OGS_SBI_SERVICE_NAME_NMBSMF_TMGI;
    relay.resource = OGS_SBI_RESOURCE_NAME_TMGI;
    relay.content_type = OGS_SBI_CONTENT_JSON_TYPE;
    relay.body = data;

    return nef_relay_build_request(res, &relay);
}

ogs_sbi_request_t *nef_tmgi_build_deallocate(nef_res_t *res, void *data)
{
    cJSON *tmgis = data, *item = NULL;
    OpenAPI_lnode_t *node = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_request_t *request = NULL;
    OpenAPI_list_t *list = OpenAPI_list_create();

    ogs_assert(tmgis);
    ogs_assert(list);

    cJSON_ArrayForEach(item, tmgis) {
        OpenAPI_tmgi_t *tmgi = OpenAPI_tmgi_parseFromJSON(item);

        if (tmgi)
            OpenAPI_list_add(list, tmgi);
    }

    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_DELETE;
    message.h.service.name = (char *)OGS_SBI_SERVICE_NAME_NMBSMF_TMGI;
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_TMGI;
    message.param.tmgi_list = list;

    request = ogs_sbi_build_request(&message);
    ogs_assert(request);

    /* the list is ours to free: ogs_sbi_message_free() is not called on this message */
    OpenAPI_list_for_each(list, node) {
        OpenAPI_tmgi_free(node->data);
    }
    OpenAPI_list_free(list);

    return request;
}

char *nef_tmgi_wrap_allocated(const char *content, const char *supp_feat)
{
    cJSON *info = content ? cJSON_Parse(content) : NULL, *doc = NULL;
    char *text = NULL;

    if (!cJSON_IsObject(info)) {
        cJSON_Delete(info);
        return NULL;
    }

    doc = cJSON_CreateObject();
    ogs_assert(doc);
    cJSON_AddItemToObject(doc, "tmgiInfo", info);
    /* the NEF supports none of the optional features of the API, so the features of both are none */
    if (supp_feat)
        cJSON_AddStringToObject(doc, "suppFeat", "0");
    text = cJSON_PrintUnformatted(doc);
    ogs_assert(text);
    cJSON_Delete(doc);

    return text;
}

static bool tmgi_equal(cJSON *a, cJSON *b)
{
    cJSON *ia = cJSON_GetObjectItemCaseSensitive(a, "mbsServiceId"), *ib = cJSON_GetObjectItemCaseSensitive(b, "mbsServiceId");
    cJSON *pa = cJSON_GetObjectItemCaseSensitive(a, "plmnId"), *pb = cJSON_GetObjectItemCaseSensitive(b, "plmnId");
    cJSON *ma = cJSON_GetObjectItemCaseSensitive(pa, "mcc"), *mb = cJSON_GetObjectItemCaseSensitive(pb, "mcc");
    cJSON *na = cJSON_GetObjectItemCaseSensitive(pa, "mnc"), *nb = cJSON_GetObjectItemCaseSensitive(pb, "mnc");

    if (!cJSON_IsString(ia) || !cJSON_IsString(ib) || !cJSON_IsString(ma) || !cJSON_IsString(mb) ||
        !cJSON_IsString(na) || !cJSON_IsString(nb))
        return false;

    return !strcasecmp(ia->valuestring, ib->valuestring) && !strcmp(ma->valuestring, mb->valuestring) &&
           !strcmp(na->valuestring, nb->valuestring);
}

static bool tmgi_in(cJSON *list, cJSON *tmgi)
{
    cJSON *item = NULL;

    cJSON_ArrayForEach(item, list) {
        if (tmgi_equal(item, tmgi))
            return true;
    }

    return false;
}

/* The TMGIs of \p list that are not in \p except, as a new array */
static cJSON *tmgis_without(cJSON *list, cJSON *except)
{
    cJSON *rest = cJSON_CreateArray(), *item = NULL;

    ogs_assert(rest);
    cJSON_ArrayForEach(item, list) {
        if (!tmgi_in(except, item))
            cJSON_AddItemToArray(rest, cJSON_Duplicate(item, 1));
    }

    return rest;
}

ogs_time_t nef_tmgi_expiry_delay(const char *expiration_time, ogs_time_t now)
{
    ogs_time_t at = 0;

    if (!expiration_time || !ogs_sbi_time_from_string(&at, (char *)expiration_time))
        return -1;

    return at > now ? at - now : 0;
}

char *nef_tmgi_expiry_notif(nef_res_t *rec)
{
    cJSON *tmgis = rec && rec->body ? cJSON_Parse(rec->body) : NULL, *doc = NULL;
    char *text = NULL;

    if (!cJSON_IsArray(tmgis) || cJSON_GetArraySize(tmgis) < 1) {
        cJSON_Delete(tmgis);
        return NULL;
    }

    doc = cJSON_CreateObject();
    ogs_assert(doc);
    cJSON_AddItemToObject(doc, "tmgis", tmgis);
    text = cJSON_PrintUnformatted(doc);
    ogs_assert(text);
    cJSON_Delete(doc);

    return text;
}

static void tmgi_timer_cb(void *data)
{
    ogs_event_t *e = ogs_event_new(NEF_EVT_TMGI_EXPIRY);

    ogs_assert(e);
    e->sbi.data = data;
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed in the TMGI expiry timer");
        ogs_event_free(e);
    }
}

/* Take \p tmgis out of every record that watches them; a record left with none ends */
static const char *release_tmgis(cJSON *tmgis, char **inherited_uri)
{
    nef_res_t *rec = NULL, *next = NULL;

    ogs_list_for_each_safe(&nef_self()->res_list[NEF_RES_TMGI_ALLOC], next, rec) {
        cJSON *held = rec->body ? cJSON_Parse(rec->body) : NULL, *rest = NULL, *item = NULL;
        bool touched = false;

        cJSON_ArrayForEach(item, tmgis) {
            if (tmgi_in(held, item))
                touched = true;
        }
        if (touched) {
            if (inherited_uri && !*inherited_uri && rec->af_notif_uri)
                *inherited_uri = ogs_strdup(rec->af_notif_uri);
            rest = tmgis_without(held, tmgis);
            if (cJSON_GetArraySize(rest) < 1) {
                nef_res_remove(rec);
            } else {
                char *text = cJSON_PrintUnformatted(rest);

                ogs_assert(text);
                nef_res_set_body(rec, text);
                cJSON_free(text);
            }
            cJSON_Delete(rest);
        }
        cJSON_Delete(held);
    }

    return NULL;
}

/*
 * The expiry time the MB-SMF returned is the time of the notification to the AF that gave a notification URI.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.2.4.
 */
nef_res_t *nef_tmgi_track(const char *notif_uri, cJSON *tmgis, const char *expiration_time)
{
    char *inherited = NULL, *text = NULL;
    ogs_time_t delay = nef_tmgi_expiry_delay(expiration_time, ogs_time_now());
    nef_res_t *rec = NULL;

    if (!cJSON_IsArray(tmgis) || cJSON_GetArraySize(tmgis) < 1)
        return NULL;

    release_tmgis(tmgis, &inherited);
    if (!notif_uri)
        notif_uri = inherited;
    if (!notif_uri || delay < 0) {
        if (inherited)
            ogs_free(inherited);
        return NULL;
    }

    text = cJSON_PrintUnformatted(tmgis);
    ogs_assert(text);
    rec = nef_res_add(NEF_RES_TMGI_ALLOC, NULL, text);
    cJSON_free(text);
    if (rec) {
        rec->af_notif_uri = ogs_strdup(notif_uri);
        ogs_assert(rec->af_notif_uri);
        rec->timer = ogs_timer_add(ogs_app()->timer_mgr, tmgi_timer_cb, OGS_UINT_TO_POINTER(rec->id));
        ogs_assert(rec->timer);
        ogs_timer_start(rec->timer, delay ? delay : ogs_time_from_msec(1));
        ogs_info("Expiry of [%d] TMGIs watched for the AF at [%s]", cJSON_GetArraySize(tmgis), notif_uri);
    }
    if (inherited)
        ogs_free(inherited);

    return rec;
}

void nef_tmgi_untrack(cJSON *tmgis)
{
    if (cJSON_IsArray(tmgis))
        release_tmgis(tmgis, NULL);
}

/* the AF named by the notification URI is told which TMGIs have run out */
void nef_tmgi_expired(nef_res_t *rec)
{
    char *text = nef_tmgi_expiry_notif(rec);

    if (text) {
        if (rec->af_notif_uri && nef_relay_notify_af(rec->af_notif_uri, text))
            ogs_info("Expiry notification of TMGIs passed on to the AF at [%s]", rec->af_notif_uri);
        else
            ogs_error("The expiry of TMGIs could not be notified to the AF");
        cJSON_free(text);
    }
    nef_res_remove(rec);
}

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, int status, const char *title,
        const char *detail, const char *cause)
{
    ogs_error("%s [%d]: %s", title, status, detail ? detail : "");
    ogs_assert(true == nef_relay_send_error(stream, status, message, title, detail, cause));
}

/*
 * The AF is checked by the afId of the body before the request goes to the MB-SMF.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.2.2.
 */
void nef_tmgi_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *op = message->h.resource.component[0];
    bool allocate = op && !strcmp(op, NEF_TMGI_OP_ALLOCATE), deallocate = op && !strcmp(op, NEF_TMGI_OP_DEALLOCATE);
    const char *detail = NULL, *cause = NULL, *supp_feat = NULL;
    cJSON *doc = NULL, *item = NULL, *area = NULL;
    nef_res_t *res = NULL;
    char *params = NULL;
    int status;

    ogs_assert(stream);

    if (!allocate && !deallocate) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Invalid resource name", op,
                "RESOURCE_URI_STRUCTURE_NOT_FOUND");
        return;
    }
    if (strcmp(message->h.method, OGS_SBI_HTTP_METHOD_POST)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", message->h.method, NULL);
        return;
    }

    doc = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    status = allocate ? nef_tmgi_check_allocate(doc, &detail, &cause) : nef_tmgi_check_deallocate(doc, &detail, &cause);
    if (status) {
        const char *title = status == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED ? "Not implemented" :
                cause && !strcmp(cause, "MANDATORY_IE_MISSING") ? "Mandatory attribute missing" : "Invalid request body";

        cJSON_Delete(doc);
        send_error(stream, message, status, title, detail, cause);
        return;
    }

    item = cJSON_GetObjectItemCaseSensitive(doc, "afId");
    if (!nef_af_is_authorized(item->valuestring)) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not authorized", NULL, NULL);
        return;
    }

    /*
     * An area of the external form is translated before the MB-SMF is chosen; an area that cannot be is one that no MB-SMF covers.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.2.2.
     */
    area = allocate ? cJSON_GetObjectItemCaseSensitive(doc, "mbsServiceArea") : NULL;
    if (allocate && !area)
        area = cJSON_GetObjectItemCaseSensitive(doc, "extMbsServiceArea");
    if (area && nef_area_form(area) == NEF_AREA_FORM_EXTERNAL) {
        cJSON *translated = nef_area_internal(area);

        if (!translated) {
            cJSON_Delete(doc);
            nef_area_send_refusal(stream, NEF_AREA_NOT_SUPPORTED, NULL);
            return;
        }
        cJSON_Delete(translated);
    }

    res = nef_res_add(NEF_RES_TMGI_OP, NULL, NULL);
    if (!res) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Too many requests", NULL, NULL);
        return;
    }

    if (allocate) {
        item = cJSON_GetObjectItemCaseSensitive(doc, "suppFeat");
        supp_feat = cJSON_IsString(item) ? item->valuestring : NULL;
        nef_res_set_body(res, NEF_TMGI_OP_ALLOCATE);
        if (supp_feat)
            res->pending_body = ogs_strdup(supp_feat);
        item = cJSON_GetObjectItemCaseSensitive(doc, "notificationUri");
        if (cJSON_IsString(item))
            res->pending_notif_uri = ogs_strdup(item->valuestring);

        params = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(doc, "tmgiParams"));
        ogs_assert(params);
        if (area) {
            char *area_text = cJSON_PrintUnformatted(area);

            ogs_assert(area_text);
            if (nef_sbi_discover_for_area(OpenAPI_service_name_nmbsmf_tmgi, NULL, nef_tmgi_build_allocate, res, stream, params,
                        area_text) != OGS_OK)
                nef_res_remove(res);
            cJSON_free(area_text);
        } else if (nef_sbi_discover_and_send(OpenAPI_service_name_nmbsmf_tmgi, NULL, nef_tmgi_build_allocate, res, stream,
                    params) != OGS_OK) {
            nef_res_remove(res);
        }
        cJSON_free(params);
    } else {
        nef_res_set_body(res, NEF_TMGI_OP_DEALLOCATE);
        res->pending_body = cJSON_PrintUnformatted(cJSON_GetObjectItemCaseSensitive(doc, "tmgis"));
        if (nef_sbi_discover_and_send(OpenAPI_service_name_nmbsmf_tmgi, NULL, nef_tmgi_build_deallocate, res, stream,
                    cJSON_GetObjectItemCaseSensitive(doc, "tmgis")) != OGS_OK)
            nef_res_remove(res);
    }
    cJSON_Delete(doc);
}

/* The operation that is refused or cannot go on: a session creation takes back what it did (the PCF context, the TMGI), the rest goes */
static void area_drop(nef_res_t *res)
{
    if (res->kind == NEF_RES_MBS_SESSION)
        nef_session_drop_creation(res);
    else
        nef_res_remove(res);
}

/*
 * The AF stream and the operation (a TMGI allocation, or an MBS session creation or its allocation of a TMGI) of the NRF discovery of
 * a request with a service area; NULL if it is not one
 */
static nef_res_t *area_allocation_of(ogs_sbi_xact_t *xact, ogs_sbi_stream_t **stream)
{
    nef_res_t *res = nef_res_find_by_id(xact->sbi_object_id);

    *stream = NULL;
    if (!res || (res->kind != NEF_RES_TMGI_OP && res->kind != NEF_RES_MBS_SESSION) || !res->area_text)
        return NULL;
    if (xact->assoc_stream_id >= OGS_MIN_POOL_ID && xact->assoc_stream_id <= OGS_MAX_POOL_ID)
        *stream = ogs_sbi_stream_find_by_id(xact->assoc_stream_id);

    return res;
}

/*
 * The MB-SMF the NRF discovered that serves all of the MBS Service Area gets the allocation; if none does, the AF is refused
 * with 403 and MBS_SERVICE_AREA_TOO_LARGE and the reduced area (the MB-SMFs together serve it), or MBS_SERVICE_AREA_NOT_SUPPORTED.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.2.2.
 */
bool nef_tmgi_area_discovered(ogs_sbi_xact_t *xact, OpenAPI_search_result_t *SearchResult)
{
    ogs_sbi_stream_t *stream = NULL;
    nef_res_t *res = area_allocation_of(xact, &stream);
    ogs_sbi_nf_instance_t **candidates = NULL;
    OpenAPI_lnode_t *node = NULL;
    cJSON *area = NULL, *reduced = NULL;
    nef_area_cover_e cover = NEF_AREA_NOT_SUPPORTED;
    char service_name[64], api_version[] = OGS_SBI_API_V1;
    int num = 0, selected = 0, found = 0;

    if (!res)
        return false;
    ogs_cpystrn(service_name, xact->service_name == OpenAPI_service_name_nmbsmf_mbssession ?
            OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION : OGS_SBI_SERVICE_NAME_NMBSMF_TMGI, sizeof(service_name));

    if (SearchResult && SearchResult->validity_period && SearchResult->nf_instances) {
        OpenAPI_list_for_each(SearchResult->nf_instances, node)
            found++;
    }
    if (found > 0) {
        candidates = ogs_calloc(found, sizeof(*candidates));
        ogs_assert(candidates);
        ogs_nnrf_disc_handle_nf_discover_search_result(SearchResult);

        OpenAPI_list_for_each(SearchResult->nf_instances, node) {
            OpenAPI_nf_profile_t *profile = node->data;
            ogs_sbi_nf_instance_t *instance = profile && profile->nf_instance_id ?
                    ogs_sbi_nf_instance_find(profile->nf_instance_id) : NULL;

            if (instance && ogs_sbi_discovery_param_is_matched(instance, OpenAPI_nf_type_MB_SMF, xact->requester_nf_type,
                        xact->discovery_option) &&
                ogs_sbi_client_find_by_service_name(instance, service_name, api_version))
                candidates[num++] = instance;
        }
    }

    area = cJSON_Parse(res->area_text);
    if (num > 0 && area)
        cover = nef_area_select_mb_smf(area, candidates, num, &selected, &reduced);
    cJSON_Delete(area);
    ogs_free(res->area_text);
    res->area_text = NULL;

    if (cover == NEF_AREA_COVERED) {
        OGS_SBI_SETUP_NF_INSTANCE(res->sbi.service_name_array[xact->service_name], candidates[selected]);
        if (!nef_sbi_send_request(candidates[selected], xact)) {
            /* the transaction has gone with the failure */
            if (stream)
                send_error(stream, NULL, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, "Cannot send the allocation", NULL, NULL);
            area_drop(res);
        }
    } else {
        /* the transaction goes first: the answer closes the stream, which removes the transactions attached to it */
        ogs_sbi_xact_remove(xact);
        if (stream)
            nef_area_send_refusal(stream, cover, reduced);
        area_drop(res);
    }
    cJSON_Delete(reduced);
    if (candidates)
        ogs_free(candidates);

    return true;
}

/* The NRF has no MB-SMF (404): no MB-SMF covers the area; any other failure of the discovery is the gateway's */
bool nef_tmgi_area_discovery_failed(ogs_sbi_xact_t *xact, int status)
{
    ogs_sbi_stream_t *stream = NULL;
    nef_res_t *res = area_allocation_of(xact, &stream);

    if (!res)
        return false;

    ogs_sbi_xact_remove(xact);
    if (stream) {
        if (status == OGS_SBI_HTTP_STATUS_NOT_FOUND)
            nef_area_send_refusal(stream, NEF_AREA_NOT_SUPPORTED, NULL);
        else
            send_error(stream, NULL, OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, "Cannot discover", NULL, NULL);
    }
    area_drop(res);

    return true;
}

/*
 * What the MB-SMF allocated goes to the AF in a TmgiAllocResponse with 200, the confirmation of a deallocation as 204.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.2.2.
 */
void nef_tmgi_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    bool ok = response->status >= 200 && response->status < 300;
    const char *content = response->http.content_length ? response->http.content : NULL;
    bool allocate = res->body && !strcmp(res->body, NEF_TMGI_OP_ALLOCATE);
    char *text = NULL;

    if (!stream) {
        ogs_error("The AF request of the TMGI operation has already gone");
    } else if (!ok) {
        nef_relay_producer_error(stream, response);
    } else if (allocate) {
        text = response->status == OGS_SBI_HTTP_STATUS_OK ? nef_tmgi_wrap_allocated(content, res->pending_body) : NULL;
        if (text) {
            cJSON *answer = cJSON_Parse(content), *at = cJSON_GetObjectItemCaseSensitive(answer, "expirationTime");

            nef_tmgi_track(res->pending_notif_uri, cJSON_GetObjectItemCaseSensitive(answer, "tmgiList"),
                    cJSON_IsString(at) ? at->valuestring : NULL);
            cJSON_Delete(answer);
            nef_relay_send(stream, OGS_SBI_HTTP_STATUS_OK, NULL, NULL, text);
            cJSON_free(text);
        } else {
            send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the MB-SMF", "TMGI allocation", NULL);
        }
    } else if (response->status == OGS_SBI_HTTP_STATUS_NO_CONTENT) {
        cJSON *gone = res->pending_body ? cJSON_Parse(res->pending_body) : NULL;

        nef_tmgi_untrack(gone);
        cJSON_Delete(gone);
        nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
    } else {
        send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the MB-SMF", "TMGI deallocation", NULL);
    }

    nef_res_remove(res);
}
