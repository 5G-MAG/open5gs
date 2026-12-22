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

#include "nnef-session.h"
#include "sbi-path.h"

#define SESSION_SERVICE OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION

/* The attributes the MB-SMF API adds to the MbsSession data type; they are not the AF's to set and not the AF's to see */
static const char *const mbsmf_extension[] = { "mbsSecurityContext", "contactPcfInd", "areaSessionPolicyId", NULL };
/* The attributes of the subscription the consumer gives and the producer does not return */
static const char *const subsc_write_only[] = { "notifyUri", "notifyCorrelationId", "nfcInstanceId", NULL };

/* The attributes of a creation request that the NEF does not serve yet: refused, never ignored */
static const char *const create_unserved[] = { "extMbsServiceArea", "associatedSessionId", "nrRedCapUeInfo", NULL };

static int bad_request(const char *name, const char **detail, const char **cause, const char *why)
{
    *detail = name;
    *cause = why;

    return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
}

static void strip(cJSON *doc, const char *const names[])
{
    int i;

    for (i = 0; names[i]; i++)
        cJSON_DeleteItemFromObjectCaseSensitive(doc, names[i]);
}

nef_session_route_e nef_session_route(const char *seg0, const char *seg1, const char *seg2)
{
    if (!seg0)
        return NEF_SESSION_ROUTE_NONE;

    if (!strcmp(seg0, NEF_RESOURCE_NAME_MBS_SESSIONS)) {
        if (!seg1)
            return NEF_SESSION_ROUTE_SESSIONS;
        if (!strcmp(seg1, NEF_RESOURCE_NAME_MBS_SESSION_SUBSCS))
            return seg2 ? NEF_SESSION_ROUTE_SUBSC : NEF_SESSION_ROUTE_SUBSCS;
        return seg2 ? NEF_SESSION_ROUTE_NONE : NEF_SESSION_ROUTE_SESSION;
    }
    if (!strcmp(seg0, NEF_RESOURCE_NAME_MBS_PP))
        return NEF_SESSION_ROUTE_PP;

    return NEF_SESSION_ROUTE_NONE;
}

/* The status subscription of a creation request or of a subscription request needs events and the URI to notify */
static int check_subscription(cJSON *subsc, const char *prefix, const char **detail, const char **cause, bool needs_session_id)
{
    static char name[64];
    cJSON *item = NULL;

    if (needs_session_id && !cJSON_GetObjectItemCaseSensitive(subsc, "mbsSessionId")) {
        snprintf(name, sizeof(name), "%s.mbsSessionId", prefix);
        return bad_request(name, detail, cause, "MANDATORY_IE_MISSING");
    }
    item = cJSON_GetObjectItemCaseSensitive(subsc, "eventList");
    if (!item) {
        snprintf(name, sizeof(name), "%s.eventList", prefix);
        return bad_request(name, detail, cause, "MANDATORY_IE_MISSING");
    }
    if (!cJSON_IsArray(item) || cJSON_GetArraySize(item) < 1) {
        snprintf(name, sizeof(name), "%s.eventList", prefix);
        return bad_request(name, detail, cause, "MANDATORY_IE_INCORRECT");
    }
    item = cJSON_GetObjectItemCaseSensitive(subsc, "notifyUri");
    if (!item) {
        snprintf(name, sizeof(name), "%s.notifyUri", prefix);
        return bad_request(name, detail, cause, "MANDATORY_IE_MISSING");
    }
    if (!cJSON_IsString(item)) {
        snprintf(name, sizeof(name), "%s.notifyUri", prefix);
        return bad_request(name, detail, cause, "MANDATORY_IE_INCORRECT");
    }

    return 0;
}

/*
 * A creation request carries afId and mbsSession, which holds the service type and either the identifier of the session or the
 * request to allocate one; the service area as a geographic area or civic address needs a translation the NEF does not have,
 * and the Rel-18 attributes need the feature 5MBS2, which the NEF does not offer.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
 */
int nef_session_check_create(cJSON *doc, const char **detail, const char **cause)
{
    static char name[64];
    cJSON *session = NULL, *item = NULL;
    int i;

    ogs_assert(detail);
    ogs_assert(cause);
    *detail = NULL;
    *cause = NULL;

    if (!cJSON_IsObject(doc))
        return bad_request("MbsSessionCreateReq", detail, cause, "MANDATORY_IE_INCORRECT");
    if (!cJSON_GetObjectItemCaseSensitive(doc, "afId"))
        return bad_request("afId", detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(doc, "afId")))
        return bad_request("afId", detail, cause, "MANDATORY_IE_INCORRECT");
    session = cJSON_GetObjectItemCaseSensitive(doc, "mbsSession");
    if (!session)
        return bad_request("mbsSession", detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_IsObject(session))
        return bad_request("mbsSession", detail, cause, "MANDATORY_IE_INCORRECT");
    if (cJSON_GetObjectItemCaseSensitive(doc, "suppFeat") && !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(doc, "suppFeat")))
        return bad_request("suppFeat", detail, cause, "MANDATORY_IE_INCORRECT");

    if (!cJSON_GetObjectItemCaseSensitive(session, "serviceType"))
        return bad_request("mbsSession.serviceType", detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_GetObjectItemCaseSensitive(session, "mbsSessionId") && !cJSON_GetObjectItemCaseSensitive(session, "tmgiAllocReq"))
        return bad_request("mbsSession.mbsSessionId", detail, cause, "MANDATORY_IE_MISSING");

    item = cJSON_GetObjectItemCaseSensitive(session, "mbsSessionSubsc");
    if (item) {
        if (!cJSON_IsObject(item))
            return bad_request("mbsSession.mbsSessionSubsc", detail, cause, "MANDATORY_IE_INCORRECT");
        i = check_subscription(item, "mbsSession.mbsSessionSubsc", detail, cause, false);
        if (i)
            return i;
    }

    for (i = 0; create_unserved[i]; i++) {
        if (cJSON_GetObjectItemCaseSensitive(session, create_unserved[i])) {
            snprintf(name, sizeof(name), "mbsSession.%s", create_unserved[i]);
            *detail = name;
            return OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED;
        }
    }

    return 0;
}

/*
 * A subscription request carries afId and the subscription, which names the session and holds the events and the URI to notify.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.5.
 */
int nef_session_check_subsc(cJSON *doc, const char **detail, const char **cause)
{
    cJSON *subsc = NULL;

    ogs_assert(detail);
    ogs_assert(cause);
    *detail = NULL;
    *cause = NULL;

    if (!cJSON_IsObject(doc))
        return bad_request("MbsSessionSubsc", detail, cause, "MANDATORY_IE_INCORRECT");
    if (!cJSON_GetObjectItemCaseSensitive(doc, "afId"))
        return bad_request("afId", detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_IsString(cJSON_GetObjectItemCaseSensitive(doc, "afId")))
        return bad_request("afId", detail, cause, "MANDATORY_IE_INCORRECT");
    subsc = cJSON_GetObjectItemCaseSensitive(doc, "subscription");
    if (!subsc)
        return bad_request("subscription", detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_IsObject(subsc))
        return bad_request("subscription", detail, cause, "MANDATORY_IE_INCORRECT");

    return check_subscription(subsc, "subscription", detail, cause, true);
}

unsigned nef_session_negotiate(const char *supp_feat)
{
    char *end = NULL;
    unsigned long bits;

    if (!supp_feat || !*supp_feat)
        return 0;

    bits = strtoul(supp_feat, &end, 16);
    if (!end || *end)
        return 0;

    return (unsigned)(bits & NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA);
}

char *nef_session_build_create(cJSON *af, const char *callback)
{
    cJSON *session = cJSON_GetObjectItemCaseSensitive(af, "mbsSession"), *copy = NULL, *doc = NULL, *subsc = NULL;
    char *text = NULL;

    if (!cJSON_IsObject(session))
        return NULL;

    copy = cJSON_Duplicate(session, 1);
    ogs_assert(copy);
    strip(copy, mbsmf_extension);
    subsc = cJSON_GetObjectItemCaseSensitive(copy, "mbsSessionSubsc");
    if (callback && cJSON_IsObject(subsc))
        nef_json_replace_string(subsc, "notifyUri", callback);

    doc = cJSON_CreateObject();
    ogs_assert(doc);
    cJSON_AddItemToObject(doc, "mbsSession", copy);
    text = cJSON_PrintUnformatted(doc);
    ogs_assert(text);
    cJSON_Delete(doc);

    return text;
}

/*
 * The answer has the session of the MB-SMF with the attributes of the NEF API; the reduced service area is returned only to an
 * AF that supports the feature, and the URI of the subscription is that of the NEF.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
 */
char *nef_session_af_create_rsp(const char *producer_body, unsigned features, bool af_named_features, const char *subsc_uri)
{
    cJSON *rsp = producer_body ? cJSON_Parse(producer_body) : NULL, *session = NULL, *out = NULL, *item = NULL, *subsc = NULL;
    char *text = NULL;

    session = cJSON_GetObjectItemCaseSensitive(rsp, "mbsSession");
    if (!cJSON_IsObject(session)) {
        cJSON_Delete(rsp);
        return NULL;
    }

    out = cJSON_CreateObject();
    ogs_assert(out);
    session = cJSON_DetachItemFromObjectCaseSensitive(rsp, "mbsSession");
    strip(session, mbsmf_extension);
    if (!(features & NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA)) {
        cJSON_DeleteItemFromObjectCaseSensitive(session, "redMbsServArea");
        cJSON_DeleteItemFromObjectCaseSensitive(session, "extRedMbsServArea");
    }
    subsc = cJSON_GetObjectItemCaseSensitive(session, "mbsSessionSubsc");
    if (cJSON_IsObject(subsc)) {
        strip(subsc, subsc_write_only);
        cJSON_DeleteItemFromObjectCaseSensitive(subsc, "mbsSessionSubscUri");
        if (subsc_uri)
            cJSON_AddStringToObject(subsc, "mbsSessionSubscUri", subsc_uri);
    }
    cJSON_AddItemToObject(out, "mbsSession", session);

    item = cJSON_DetachItemFromObjectCaseSensitive(rsp, "eventList");
    if (cJSON_IsObject(item))
        cJSON_AddItemToObject(out, "eventList", item);
    else
        cJSON_Delete(item);

    if (af_named_features) {
        char feat[16];

        snprintf(feat, sizeof(feat), "%x", features);
        cJSON_AddStringToObject(out, "suppFeat", feat);
    }

    text = cJSON_PrintUnformatted(out);
    ogs_assert(text);
    cJSON_Delete(out);
    cJSON_Delete(rsp);

    return text;
}

/*
 * A service area the MB-SMF reduced goes to the AF in the MbsSessionUpdateResp.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.3.
 */
char *nef_session_af_update_rsp(const char *producer_body)
{
    cJSON *rsp = producer_body ? cJSON_Parse(producer_body) : NULL, *session = NULL, *out = NULL, *area = NULL;
    char *text = NULL;

    session = cJSON_GetObjectItemCaseSensitive(rsp, "mbsSession");
    if (cJSON_IsObject(session)) {
        out = cJSON_CreateObject();
        ogs_assert(out);
        area = cJSON_GetObjectItemCaseSensitive(session, "redMbsServArea");
        if (area) {
            cJSON_AddItemToObject(out, "reducedMbsServArea", cJSON_Duplicate(area, 1));
        } else {
            area = cJSON_GetObjectItemCaseSensitive(session, "extRedMbsServArea");
            if (area)
                cJSON_AddItemToObject(out, "reducedExtMbsServArea", cJSON_Duplicate(area, 1));
        }
        if (area) {
            text = cJSON_PrintUnformatted(out);
            ogs_assert(text);
        }
        cJSON_Delete(out);
    }
    cJSON_Delete(rsp);

    return text;
}

char *nef_session_build_subscribe(cJSON *af, const char *callback)
{
    cJSON *subsc = cJSON_GetObjectItemCaseSensitive(af, "subscription"), *copy = NULL, *doc = NULL;
    char *text = NULL;

    if (!cJSON_IsObject(subsc))
        return NULL;

    copy = cJSON_Duplicate(subsc, 1);
    ogs_assert(copy);
    if (callback)
        nef_json_replace_string(copy, "notifyUri", callback);

    doc = cJSON_CreateObject();
    ogs_assert(doc);
    cJSON_AddItemToObject(doc, "subscription", copy);
    text = cJSON_PrintUnformatted(doc);
    ogs_assert(text);
    cJSON_Delete(doc);

    return text;
}

/*
 * The MB-SMF returns the events it subscribed and the time the subscription expires, which the AF representation then holds.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.6.2.
 */
char *nef_session_subsc_answer(const char *af_text, const char *producer_body)
{
    static const char *const names[] = { "mbsSessionId", "areaSessionId", "eventList", "expiryTime", NULL };
    cJSON *af = af_text ? cJSON_Parse(af_text) : NULL, *rsp = producer_body ? cJSON_Parse(producer_body) : NULL;
    cJSON *mine = cJSON_GetObjectItemCaseSensitive(af, "subscription"), *theirs = cJSON_GetObjectItemCaseSensitive(rsp, "subscription");
    char *text = NULL;
    int i;

    if (!cJSON_IsObject(af) || !cJSON_IsObject(mine)) {
        cJSON_Delete(af);
        cJSON_Delete(rsp);
        return NULL;
    }

    if (cJSON_IsObject(theirs)) {
        for (i = 0; names[i]; i++) {
            cJSON *item = cJSON_GetObjectItemCaseSensitive(theirs, names[i]);

            if (item) {
                cJSON_DeleteItemFromObjectCaseSensitive(mine, names[i]);
                cJSON_AddItemToObject(mine, names[i], cJSON_Duplicate(item, 1));
            }
        }
    }

    text = cJSON_PrintUnformatted(af);
    ogs_assert(text);
    cJSON_Delete(af);
    cJSON_Delete(rsp);

    return text;
}

char *nef_session_af_subsc(const char *stored_text, const char *id)
{
    cJSON *doc = stored_text ? cJSON_Parse(stored_text) : NULL, *subsc = cJSON_GetObjectItemCaseSensitive(doc, "subscription");
    char *text = NULL;

    if (!cJSON_IsObject(doc) || !cJSON_IsObject(subsc)) {
        cJSON_Delete(doc);
        return NULL;
    }

    strip(subsc, subsc_write_only);
    cJSON_DeleteItemFromObjectCaseSensitive(doc, "subscriptionId");
    cJSON_AddStringToObject(doc, "subscriptionId", id);
    text = cJSON_PrintUnformatted(doc);
    ogs_assert(text);
    cJSON_Delete(doc);

    return text;
}

char *nef_session_af_notif(cJSON *producer)
{
    cJSON *events = cJSON_GetObjectItemCaseSensitive(producer, "eventList"), *out = NULL;
    char *text = NULL;

    if (!cJSON_IsObject(events))
        return NULL;

    out = cJSON_CreateObject();
    ogs_assert(out);
    cJSON_AddItemToObject(out, "eventList", cJSON_Duplicate(events, 1));
    text = cJSON_PrintUnformatted(out);
    ogs_assert(text);
    cJSON_Delete(out);

    return text;
}

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, int status, const char *title,
        const char *detail, const char *cause)
{
    ogs_error("%s [%d]: %s", title, status, detail ? detail : "");
    ogs_assert(true == ogs_sbi_server_send_error(stream, status, message, title, detail, cause));
}

/* {apiRoot}/3gpp-mbs-session/v1/mbs-sessions/{id}, or .../mbs-sessions/subscriptions/{id} for a subscription */
static char *nef_uri_of(ogs_sbi_stream_t *stream, const char *res_id, bool subscription)
{
    ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
    ogs_sbi_header_t h;

    ogs_assert(server);

    memset(&h, 0, sizeof(h));
    h.service.name = (char *)NEF_API_NAME_MBS_SESSION;
    h.api.version = (char *)OGS_SBI_API_V1;
    h.resource.component[0] = (char *)NEF_RESOURCE_NAME_MBS_SESSIONS;
    h.resource.component[1] = (char *)(subscription ? NEF_RESOURCE_NAME_MBS_SESSION_SUBSCS : res_id);
    h.resource.component[2] = (char *)(subscription ? res_id : NULL);

    return ogs_sbi_server_uri(server, &h);
}

/* Send \p method to the MB-SMF for \p res; the resource ids below mbs-sessions are those of the MB-SMF */
static int forward(nef_res_t *res, ogs_sbi_stream_t *stream, const char *method, const char *content_type, const char *body,
        bool subscription)
{
    char *producer_id = res->producer_uri ? nef_uri_last_segment(res->producer_uri) : NULL;
    nef_relay_t relay;
    int rv;

    memset(&relay, 0, sizeof(relay));
    relay.method = method;
    relay.service_name = SESSION_SERVICE;
    relay.resource = NEF_RESOURCE_NAME_MBS_SESSIONS;
    if (subscription) {
        relay.res_id = NEF_RESOURCE_NAME_MBS_SESSION_SUBSCS;
        relay.res_id2 = producer_id;
    } else {
        relay.res_id = producer_id;
    }
    relay.content_type = content_type;
    relay.body = body;

    rv = nef_sbi_discover_and_send(OpenAPI_service_name_nmbsmf_mbssession, NULL, nef_relay_build_request, res, stream, &relay);

    if (producer_id)
        ogs_free(producer_id);

    return rv;
}

static void remove_with_link(nef_res_t *res)
{
    nef_res_t *other = res->link_id ? nef_res_find_by_id(res->link_id) : NULL;

    if (other)
        other->link_id = 0;
    nef_res_remove(res);
}

/* The creation of a session that the MB-SMF has not answered leaves nothing behind, nor does its subscription */
static void drop_creation(nef_res_t *res)
{
    nef_res_t *subsc = res->link_id ? nef_res_find_by_id(res->link_id) : NULL;

    if (subsc && !subsc->producer_uri)
        nef_res_remove(subsc);
    nef_res_remove(res);
}

/*
 * The AF is checked by the afId of the body, and later requests by the afId of the AF that created the resource, as they carry
 * none. Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
 */
static bool authorized(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message)
{
    if (nef_af_is_authorized(res->af_id))
        return true;

    send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not authorized", NULL, NULL);

    return false;
}

static void set_af_id(nef_res_t *res, const char *af_id)
{
    if (res->af_id)
        ogs_free(res->af_id);
    res->af_id = ogs_strdup(af_id);
    ogs_assert(res->af_id);
}

static void handle_create(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = request->http.content ? cJSON_Parse(request->http.content) : NULL, *item = NULL, *subsc = NULL;
    nef_res_t *res = NULL, *sub = NULL;
    char *callback = NULL, *body = NULL;
    int status = nef_session_check_create(doc, &detail, &cause);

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

    res = nef_res_add(NEF_RES_MBS_SESSION, NULL, NULL);
    if (!res) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Too many resources", NULL, NULL);
        return;
    }
    set_af_id(res, item->valuestring);
    item = cJSON_GetObjectItemCaseSensitive(doc, "suppFeat");
    if (cJSON_IsString(item)) {
        res->supp_feat = nef_session_negotiate(item->valuestring);
        res->pending_body = ogs_strdup(item->valuestring);
        ogs_assert(res->pending_body);
    }

    subsc = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsSession"), "mbsSessionSubsc");
    if (subsc) {
        /* the subscription of the AF is a resource of the NEF of its own, whose notifications the NEF takes over */
        sub = nef_res_add(NEF_RES_MBS_SESSION_SUBSC, NULL, NULL);
        if (!sub) {
            nef_res_remove(res);
            cJSON_Delete(doc);
            send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Too many resources", NULL, NULL);
            return;
        }
        set_af_id(sub, res->af_id);
        res->link_id = sub->id;
        sub->link_id = res->id;
        callback = nef_callback_uri_of(ogs_sbi_server_from_stream(stream), NEF_CALLBACK_RESOURCE_SESSION_STATUS, sub->res_id);
        ogs_assert(callback);
        item = cJSON_GetObjectItemCaseSensitive(subsc, "notifyUri");
        sub->af_notif_uri = ogs_strdup(item->valuestring);
        ogs_assert(sub->af_notif_uri);
        {
            cJSON *stored = cJSON_CreateObject();
            char *text = NULL;

            ogs_assert(stored);
            cJSON_AddStringToObject(stored, "afId", res->af_id);
            cJSON_AddItemToObject(stored, "subscription", cJSON_Duplicate(subsc, 1));
            text = cJSON_PrintUnformatted(stored);
            ogs_assert(text);
            nef_res_set_body(sub, text);
            cJSON_free(text);
            cJSON_Delete(stored);
        }
    }

    body = nef_session_build_create(doc, callback);
    ogs_assert(body);
    if (callback)
        ogs_free(callback);
    cJSON_Delete(doc);

    if (forward(res, stream, OGS_SBI_HTTP_METHOD_POST, OGS_SBI_CONTENT_JSON_TYPE, body, false) != OGS_OK)
        drop_creation(res);
    cJSON_free(body);
}

/*
 * The AF names the changes as an array of PatchItem; a service area given as geographic areas or civic addresses needs the
 * translation the NEF does not have.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.3.
 */
static void handle_update(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    cJSON *doc = request->http.content ? cJSON_Parse(request->http.content) : NULL, *item = NULL;

    if (!cJSON_IsArray(doc) || cJSON_GetArraySize(doc) < 1) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The request body is not an array of PatchItem",
                "MbsSession", "MANDATORY_IE_INCORRECT");
        return;
    }
    cJSON_ArrayForEach(item, doc) {
        cJSON *path = cJSON_GetObjectItemCaseSensitive(item, "path");

        if (!cJSON_IsString(path) || !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(item, "op"))) {
            cJSON_Delete(doc);
            send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "A PatchItem lacks op or path", "MbsSession",
                    "MANDATORY_IE_MISSING");
            return;
        }
        if (!strncmp(path->valuestring, "/extMbsServiceArea", 18)) {
            cJSON_Delete(doc);
            send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, "Not implemented", "extMbsServiceArea", NULL);
            return;
        }
    }
    cJSON_Delete(doc);

    forward(res, stream, OGS_SBI_HTTP_METHOD_PATCH, OGS_SBI_CONTENT_PATCH_TYPE, request->http.content, false);
}

static void handle_subscribe(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = request->http.content ? cJSON_Parse(request->http.content) : NULL, *item = NULL;
    nef_res_t *res = NULL;
    char *callback = NULL, *body = NULL, *stored = NULL;
    int status = nef_session_check_subsc(doc, &detail, &cause);

    if (status) {
        const char *title = cause && !strcmp(cause, "MANDATORY_IE_MISSING") ? "Mandatory attribute missing" :
                "Invalid request body";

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

    res = nef_res_add(NEF_RES_MBS_SESSION_SUBSC, NULL, NULL);
    if (!res) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Too many resources", NULL, NULL);
        return;
    }
    set_af_id(res, item->valuestring);
    item = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "subscription"), "notifyUri");
    res->af_notif_uri = ogs_strdup(item->valuestring);
    ogs_assert(res->af_notif_uri);
    stored = cJSON_PrintUnformatted(doc);
    ogs_assert(stored);
    nef_res_set_body(res, stored);
    cJSON_free(stored);

    callback = nef_callback_uri_of(ogs_sbi_server_from_stream(stream), NEF_CALLBACK_RESOURCE_SESSION_STATUS, res->res_id);
    ogs_assert(callback);
    body = nef_session_build_subscribe(doc, callback);
    ogs_assert(body);
    ogs_free(callback);
    cJSON_Delete(doc);

    if (forward(res, stream, OGS_SBI_HTTP_METHOD_POST, OGS_SBI_CONTENT_JSON_TYPE, body, true) != OGS_OK)
        nef_res_remove(res);
    cJSON_free(body);
}

void nef_session_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *method = message->h.method;
    const char *seg1 = message->h.resource.component[1], *seg2 = message->h.resource.component[2];
    nef_session_route_e route = nef_session_route(message->h.resource.component[0], seg1, seg2);
    nef_res_t *res = NULL;

    ogs_assert(stream);

    switch (route) {
    case NEF_SESSION_ROUTE_SESSIONS:
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST))
            handle_create(stream, message, request);
        else
            send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", method, NULL);
        break;

    case NEF_SESSION_ROUTE_SESSION:
        res = nef_res_find(NEF_RES_MBS_SESSION, seg1);
        if (strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) && strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", method, NULL);
        } else if (!res || !res->producer_uri) {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not found", message->h.uri, "MBS_SESSION_CONTEXT_NOT_FOUND");
        } else if (authorized(res, stream, message)) {
            if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH))
                handle_update(res, stream, message, request);
            else
                forward(res, stream, OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL, false);
        }
        break;

    case NEF_SESSION_ROUTE_SUBSCS:
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
            handle_subscribe(stream, message, request);
        } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
            /*
             * The collection answers with the subscriptions the NEF manages.
             * Basis: 3GPP TS 29.522 V19.7.0, clause 5.20.2.4.3.1.
             */
            cJSON *array = cJSON_CreateArray();
            char *text = NULL;

            ogs_assert(array);
            ogs_list_for_each(&nef_self()->res_list[NEF_RES_MBS_SESSION_SUBSC], res) {
                char *af = res->producer_uri ? nef_session_af_subsc(res->body, res->res_id) : NULL;

                if (af) {
                    cJSON_AddItemToArray(array, cJSON_Parse(af));
                    cJSON_free(af);
                }
            }
            text = cJSON_PrintUnformatted(array);
            ogs_assert(text);
            nef_relay_send(stream, OGS_SBI_HTTP_STATUS_OK, NULL, NULL, text);
            cJSON_free(text);
            cJSON_Delete(array);
        } else {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", method, NULL);
        }
        break;

    case NEF_SESSION_ROUTE_SUBSC:
        res = nef_res_find(NEF_RES_MBS_SESSION_SUBSC, seg2);
        if (strcmp(method, OGS_SBI_HTTP_METHOD_GET) && strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", method, NULL);
        } else if (!res || !res->producer_uri) {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not found", message->h.uri, NULL);
        } else if (authorized(res, stream, message)) {
            if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
                char *af = nef_session_af_subsc(res->body, res->res_id);

                ogs_assert(af);
                nef_relay_send(stream, OGS_SBI_HTTP_STATUS_OK, NULL, NULL, af);
                cJSON_free(af);
            } else {
                forward(res, stream, OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL, true);
            }
        }
        break;

    case NEF_SESSION_ROUTE_PP:
        /* the provisioning of MBS parameters is a service of the UDM (Nudm_ParameterProvision) the NEF does not call yet */
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, "Not implemented", NEF_RESOURCE_NAME_MBS_PP, NULL);
        break;

    default:
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Invalid resource name",
                message->h.resource.component[0], NULL);
        break;
    }
}

static void handle_session_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response, const char *content)
{
    const char *method = response->h.method;

    if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
        const char *producer_location = ogs_sbi_header_get(response->http.headers, OGS_SBI_LOCATION);
        nef_res_t *sub = res->link_id ? nef_res_find_by_id(res->link_id) : NULL;
        cJSON *rsp = content ? cJSON_Parse(content) : NULL, *session = NULL, *subsc_uri = NULL;
        char *af_body = NULL, *location = NULL, *subsc_location = NULL;

        if (response->status != OGS_SBI_HTTP_STATUS_CREATED || !producer_location || !content) {
            ogs_error("The MBS session was not created as TS 29.532 says: status [%d]", response->status);
            cJSON_Delete(rsp);
            drop_creation(res);
            send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the MB-SMF", "MBS session", NULL);
            return;
        }

        /* the subscription made with the session is held by the MB-SMF under the URI it returned */
        session = cJSON_GetObjectItemCaseSensitive(rsp, "mbsSession");
        subsc_uri = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(session, "mbsSessionSubsc"),
                "mbsSessionSubscUri");
        if (sub && cJSON_IsString(subsc_uri)) {
            sub->producer_uri = ogs_strdup(subsc_uri->valuestring);
            ogs_assert(sub->producer_uri);
            subsc_location = nef_uri_of(stream, sub->res_id, true);
        } else if (sub) {
            ogs_error("The MB-SMF returned no URI for the subscription of the MBS session creation");
            nef_res_remove(sub);
            res->link_id = 0;
            sub = NULL;
        }

        af_body = nef_session_af_create_rsp(content, res->supp_feat, res->pending_body != NULL, subsc_location);
        cJSON_Delete(rsp);
        if (!af_body) {
            if (sub)
                nef_res_remove(sub);
            res->link_id = 0;
            nef_res_remove(res);
            send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the MB-SMF", "MBS session", NULL);
            if (subsc_location)
                ogs_free(subsc_location);
            return;
        }

        res->producer_uri = ogs_strdup(producer_location);
        ogs_assert(res->producer_uri);
        location = nef_uri_of(stream, res->res_id, false);
        ogs_assert(location);
        nef_relay_send(stream, OGS_SBI_HTTP_STATUS_CREATED, NULL, location, af_body);
        ogs_free(location);
        cJSON_free(af_body);
        if (subsc_location)
            ogs_free(subsc_location);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        char *af_body = response->status == OGS_SBI_HTTP_STATUS_OK && (res->supp_feat & NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA) ?
                nef_session_af_update_rsp(content) : NULL;

        /* only an AF that supports the feature is told that the service area was reduced */
        if (af_body) {
            nef_relay_send(stream, OGS_SBI_HTTP_STATUS_OK, NULL, NULL, af_body);
            cJSON_free(af_body);
        } else {
            nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
        }
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        nef_res_t *sub = res->link_id ? nef_res_find_by_id(res->link_id) : NULL;

        if (sub)
            nef_res_remove(sub);
        res->link_id = 0;
        nef_res_remove(res);
        nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
        return;
    } else {
        ogs_error("Unexpected method [%s]", method);
        send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the MB-SMF", "MBS session", NULL);
    }

    if (res->pending_body && strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
        ogs_free(res->pending_body);
        res->pending_body = NULL;
    }
}

static void handle_subsc_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response, const char *content)
{
    const char *method = response->h.method;

    if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
        const char *producer_location = ogs_sbi_header_get(response->http.headers, OGS_SBI_LOCATION);
        char *stored = NULL, *af_body = NULL, *location = NULL;

        if (response->status != OGS_SBI_HTTP_STATUS_CREATED || !producer_location || !content) {
            ogs_error("The status subscription was not created as TS 29.532 says: status [%d]", response->status);
            nef_res_remove(res);
            send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the MB-SMF", "MBS session subscription",
                    NULL);
            return;
        }

        stored = nef_session_subsc_answer(res->body, content);
        if (!stored) {
            nef_res_remove(res);
            send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the MB-SMF", "MBS session subscription",
                    NULL);
            return;
        }
        nef_res_set_body(res, stored);
        cJSON_free(stored);
        res->producer_uri = ogs_strdup(producer_location);
        ogs_assert(res->producer_uri);

        af_body = nef_session_af_subsc(res->body, res->res_id);
        ogs_assert(af_body);
        location = nef_uri_of(stream, res->res_id, true);
        ogs_assert(location);
        nef_relay_send(stream, OGS_SBI_HTTP_STATUS_CREATED, NULL, location, af_body);
        ogs_free(location);
        cJSON_free(af_body);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        remove_with_link(res);
        nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
    } else {
        ogs_error("Unexpected method [%s]", method);
        send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the MB-SMF", "MBS session subscription", NULL);
    }
}

void nef_session_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    bool ok = response->status >= 200 && response->status < 300;
    const char *content = response->http.content_length ? response->http.content : NULL;

    ogs_assert(res);
    ogs_assert(response);

    if (!stream) {
        ogs_error("The AF request on the MBSSession API has already gone");
        if (!res->producer_uri) {
            if (res->kind == NEF_RES_MBS_SESSION)
                drop_creation(res);
            else
                nef_res_remove(res);
        }
        return;
    }

    if (!ok) {
        /* a failed creation leaves nothing behind; the error of the MB-SMF, with its cause, is the answer to the AF */
        if (!res->producer_uri) {
            if (res->kind == NEF_RES_MBS_SESSION)
                drop_creation(res);
            else
                nef_res_remove(res);
        } else if (res->pending_body && res->kind == NEF_RES_MBS_SESSION) {
            ogs_free(res->pending_body);
            res->pending_body = NULL;
        }
        nef_relay_producer_error(stream, response);
        return;
    }

    if (res->kind == NEF_RES_MBS_SESSION)
        handle_session_response(res, stream, response, content);
    else
        handle_subsc_response(res, stream, response, content);
}

/*
 * The notification of the MB-SMF reaches the AF at the URI the AF gave for the subscription, and the MB-SMF is answered once the
 * NEF has taken it over.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.7.
 */
void nef_session_handle_notification(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *id = message->h.resource.component[1];
    nef_res_t *res = NULL;
    cJSON *doc = NULL;
    char *text = NULL;

    ogs_assert(stream);

    if (!message->h.resource.component[0] ||
        strcmp(message->h.resource.component[0], NEF_CALLBACK_RESOURCE_SESSION_STATUS) || !id) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Invalid resource name",
                message->h.resource.component[0], NULL);
        return;
    }
    if (strcmp(message->h.method, OGS_SBI_HTTP_METHOD_POST)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", message->h.method, NULL);
        return;
    }

    res = nef_res_find(NEF_RES_MBS_SESSION_SUBSC, id);
    if (!res || !res->af_notif_uri) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Unknown subscription", id, NULL);
        return;
    }

    doc = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    text = nef_session_af_notif(doc);
    cJSON_Delete(doc);
    if (!text) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The notification has no eventList", id,
                "MANDATORY_IE_MISSING");
        return;
    }

    if (nef_relay_notify_af(res->af_notif_uri, text))
        ogs_info("Notification of subscription [%s] passed on to the AF at [%s]", id, res->af_notif_uri);
    else
        ogs_error("The notification of subscription [%s] could not be sent to the AF", id);
    cJSON_free(text);

    nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
}
