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

#include "nnef-relay-api.h"
#include "sbi-path.h"

/*
 * Neither API of the user service has a feature, so the NEF names none to the MBSF, and answers none.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.26.6.
 */
static const nef_feature_t mbs_us_features[] = { { 0, 0 } };

/*
 * The features the NEF passes on between the AF and the MBSF, by name: 5MBS2, MBSErrorHandling and MBSPatchEnh. The MBSEventsExt
 * feature of the MBSF has no counterpart in the API of the NEF.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.27.6.
 */
static const nef_feature_t mbs_ingest_features[] = { { 3, 1 }, { 4, 3 }, { 5, 4 }, { 0, 0 } };

static const char *const mbs_us_required[] = {
    "extServiceIds", "servType", "servClass", "servAnnModes", "servNameDescs", NULL
};

/*
 * The body types are those of TS 29.580, so the required attributes are those of its MBSUserService schema.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.26.5.1.
 */
const nef_api_t nef_api_mbs_us = {
    NEF_API_NAME_MBS_US, NEF_RESOURCE_NAME_MBS_USER_SERVICES, NEF_RES_MBS_USER_SERVICE,
    "nmbsf-mbs-us", OpenAPI_service_name_nmbsf_mbs_us, mbs_us_required, "MBS User Service", NULL, NEF_RES_NONE, NULL,
    mbs_us_features
};

static const char *const mbs_ingest_session_required[] = { "mbsUserServId", "mbsDisSessInfos", NULL };

/*
 * The body types are those of TS 29.580, so the required attributes are those of its MBSUserDataIngSession schema.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.27.2.2.3.2.
 */
const nef_api_t nef_api_mbs_ingest_session = {
    NEF_API_NAME_MBS_UD_INGEST, NEF_RESOURCE_NAME_SESSIONS, NEF_RES_MBS_INGEST_SESSION,
    "nmbsf-mbs-ud-ingest", OpenAPI_service_name_nmbsf_mbs_ud_ingest, mbs_ingest_session_required,
    "MBS User Data Ingest Session", "mbsUserServId", NEF_RES_MBS_USER_SERVICE, NULL, mbs_ingest_features
};

static const char *const mbs_ingest_subsc_required[] = { "mbsIngSessionId", "eventSubscs", "notifUri", NULL };

/*
 * The body types are those of TS 29.580; a subscription names an ingest session of the NEF and holds a notification URI of the AF.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.27.2.4.3.2.
 */
const nef_api_t nef_api_mbs_ingest_subsc = {
    NEF_API_NAME_MBS_UD_INGEST, NEF_RESOURCE_NAME_STATUS_SUBSCRIPTIONS, NEF_RES_MBS_INGEST_SUBSC,
    "nmbsf-mbs-ud-ingest", OpenAPI_service_name_nmbsf_mbs_ud_ingest, mbs_ingest_subsc_required,
    "MBS User Data Ingest Session Status Subscription", "mbsIngSessionId", NEF_RES_MBS_INGEST_SESSION, "notifUri", NULL
};

static const nef_api_t *const apis[] = { &nef_api_mbs_us, &nef_api_mbs_ingest_session, &nef_api_mbs_ingest_subsc, NULL };

const nef_api_t *nef_api_find_by_kind(nef_res_kind_e kind)
{
    int i;

    for (i = 0; apis[i]; i++) {
        if (apis[i]->kind == kind)
            return apis[i];
    }

    return NULL;
}

const nef_api_t *nef_api_find(const char *nbi_name, const char *collection)
{
    int i;

    if (!nbi_name || !collection)
        return NULL;

    for (i = 0; apis[i]; i++) {
        if (!strcmp(apis[i]->nbi_name, nbi_name) && !strcmp(apis[i]->collection, collection))
            return apis[i];
    }

    return NULL;
}

static unsigned map_features(const nef_feature_t *map, unsigned bits, bool to_producer)
{
    unsigned out = 0;
    int i;

    for (i = 0; map && (map[i].nef_number || map[i].producer_number); i++) {
        unsigned from = to_producer ? map[i].nef_number : map[i].producer_number;
        unsigned to = to_producer ? map[i].producer_number : map[i].nef_number;

        if (from && to && (bits & (1u << (from - 1))))
            out |= 1u << (to - 1);
    }

    return out;
}

unsigned nef_features_to_producer(const nef_feature_t *map, unsigned nef_bits)
{
    return map_features(map, nef_bits, true);
}

unsigned nef_features_from_producer(const nef_feature_t *map, unsigned producer_bits)
{
    return map_features(map, producer_bits, false);
}

/* The bitmask of a SupportedFeatures string (TS 29.571 clause 5.2.2); the features above the 32nd are not those of any API here */
static bool parse_features(const cJSON *value, unsigned *bits)
{
    const char *text = cJSON_IsString(value) ? value->valuestring : NULL;
    size_t len = text ? strlen(text) : 0;

    if (!text || strspn(text, "0123456789abcdefABCDEF") != len)
        return false;
    *bits = len ? (unsigned)(strtoull(len > 8 ? text + len - 8 : text, NULL, 16) & 0xffffffffu) : 0;

    return true;
}

static void set_features(cJSON *doc, unsigned bits)
{
    char text[16];
    cJSON *value = NULL;

    snprintf(text, sizeof(text), "%x", bits);
    value = cJSON_CreateString(text);
    ogs_assert(value);
    cJSON_ReplaceItemInObjectCaseSensitive(doc, "suppFeat", value);
}

/*
 * The features are negotiated for each API, so the NEF negotiates them separately with the AF and with the MBSF, by name.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 6.6.2.
 */
int nef_api_features_to_producer(const nef_api_t *api, cJSON *doc, unsigned *af_bits, bool *named)
{
    cJSON *value = cJSON_GetObjectItemCaseSensitive(doc, "suppFeat");
    unsigned bits = 0, supported = 0;
    int i;

    *af_bits = 0;
    *named = false;
    if (!api->features || !value)
        return 0;
    if (!parse_features(value, &bits))
        return -1;

    for (i = 0; api->features[i].nef_number || api->features[i].producer_number; i++) {
        if (api->features[i].nef_number)
            supported |= 1u << (api->features[i].nef_number - 1);
    }
    *af_bits = bits & supported;
    *named = true;
    set_features(doc, nef_features_to_producer(api->features, bits));

    return 0;
}

bool nef_api_features_to_af(const nef_api_t *api, cJSON *doc, unsigned af_bits, bool af_named, unsigned *effective)
{
    cJSON *value = cJSON_GetObjectItemCaseSensitive(doc, "suppFeat");
    unsigned bits = 0, producer = 0;

    if (effective)
        *effective = 0;
    if (!api->features || !cJSON_IsObject(doc))
        return false;

    /* a producer that names no feature supports none, and an attribute that is not a bitmask counts as none */
    if (value && parse_features(value, &producer))
        bits = nef_features_from_producer(api->features, producer) & af_bits;
    if (effective)
        *effective = bits;

    if (!af_named) {
        if (!value)
            return false;
        cJSON_DeleteItemFromObjectCaseSensitive(doc, "suppFeat");
        return true;
    }
    if (value)
        set_features(doc, bits);
    else {
        char text[16];

        snprintf(text, sizeof(text), "%x", bits);
        cJSON_AddStringToObject(doc, "suppFeat", text);
    }

    return true;
}

cJSON *nef_json_merge_patch(cJSON *target, cJSON *patch)
{
    cJSON *member = NULL;

    if (!cJSON_IsObject(patch)) {
        cJSON_Delete(target);
        return cJSON_Duplicate(patch, 1);
    }
    if (!cJSON_IsObject(target)) {
        cJSON_Delete(target);
        target = cJSON_CreateObject();
        ogs_assert(target);
    }

    cJSON_ArrayForEach(member, patch) {
        if (cJSON_IsNull(member)) {
            cJSON_DeleteItemFromObjectCaseSensitive(target, member->string);
        } else {
            cJSON *old = cJSON_DetachItemFromObjectCaseSensitive(target, member->string);

            cJSON_AddItemToObject(target, member->string, nef_json_merge_patch(old, member));
        }
    }

    return target;
}

/*
 * The AF names a resource of the NEF by the id the NEF assigned, which the producer does not know; the id is mapped both ways.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.26.2.3.2.
 */
bool nef_json_map_reference(cJSON *doc, const char *member, nef_res_kind_e kind, bool to_producer)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(doc, member);
    nef_res_t *res = NULL;
    char *id = NULL;
    bool mapped = false;

    if (!cJSON_IsString(item) || !item->valuestring)
        return false;

    if (to_producer) {
        res = nef_res_find(kind, item->valuestring);
        if (res && res->producer_uri)
            id = nef_uri_last_segment(res->producer_uri);
        mapped = id != NULL;
    } else {
        ogs_list_for_each(&nef_self()->res_list[kind], res) {
            char *last = res->producer_uri ? nef_uri_last_segment(res->producer_uri) : NULL;
            bool same = last && !strcmp(last, item->valuestring);

            if (last)
                ogs_free(last);
            if (same) {
                id = ogs_strdup(res->res_id);
                ogs_assert(id);
                mapped = true;
                break;
            }
        }
    }

    if (mapped) {
        cJSON *replacement = cJSON_CreateString(id);

        ogs_assert(replacement);
        cJSON_ReplaceItemInObjectCaseSensitive(doc, member, replacement);
    }
    if (id)
        ogs_free(id);

    return mapped;
}

/*
 * The attributes of the MBS User Data Ingest Session API that belong to a feature: where in the body (the top level, or the values of
 * the map of distribution sessions), their name, and the feature of the API of the NEF (its bit).
 */
static const struct {
    bool in_distribution_sessions;
    const char *name;
    unsigned feature;
} ingest_gated[] = {
    { false, "actPeriodsRepRule", 1u << 2 },                /* 5MBS2 */
    { true, "associatedSessionId", 1u << 2 },
    { true, "nrRedCapUeInfo", 1u << 2 },
    { false, "failedDistSessions", 1u << 3 },               /* MBSErrorHandling */
    { false, "redMbsServAreaInfo", 1u << 3 },
};

/*
 * Attributes of a feature are sent only if the feature is supported.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 6.6.2.
 */
int nef_api_strip_ungranted(const nef_api_t *api, cJSON *doc, unsigned nef_bits)
{
    cJSON *infos, *info;
    int i, n = 0;

    if (api->features != mbs_ingest_features || !cJSON_IsObject(doc))
        return 0;

    infos = cJSON_GetObjectItemCaseSensitive(doc, "mbsDisSessInfos");
    for (i = 0; i < (int)OGS_ARRAY_SIZE(ingest_gated); i++) {
        if (nef_bits & ingest_gated[i].feature)
            continue;
        if (!ingest_gated[i].in_distribution_sessions) {
            if (cJSON_GetObjectItemCaseSensitive(doc, ingest_gated[i].name)) {
                cJSON_DeleteItemFromObjectCaseSensitive(doc, ingest_gated[i].name);
                n++;
            }
        } else if (cJSON_IsObject(infos)) {
            cJSON_ArrayForEach(info, infos) {
                if (cJSON_IsObject(info) && cJSON_GetObjectItemCaseSensitive(info, ingest_gated[i].name)) {
                    cJSON_DeleteItemFromObjectCaseSensitive(info, ingest_gated[i].name);
                    n++;
                }
            }
        }
    }

    return n;
}

bool nef_api_map_request(const nef_api_t *api, cJSON *doc, unsigned af_bits, bool features_changed)
{
    bool changed = features_changed;

    if (nef_api_strip_ungranted(api, doc, af_bits) > 0)
        changed = true;
    if (api->ref_member)
        changed = nef_json_map_reference(doc, api->ref_member, api->ref_kind, true) || changed;

    return changed;
}

/*
 * The body to send to the producer, NULL if it is the AF's: the reference of the API is mapped when it names a resource of the
 * NEF, and the notification URI of the AF is replaced by the callback URI of the NEF, so the notifications come to the NEF.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.6.9.
 */
static char *producer_body(const nef_api_t *api, nef_res_t *res, ogs_sbi_stream_t *stream, cJSON *doc, unsigned af_bits,
        bool features_changed)
{
    bool changed = nef_api_map_request(api, doc, af_bits, features_changed);

    if (api->notif_member) {
        cJSON *uri = cJSON_GetObjectItemCaseSensitive(doc, api->notif_member);

        if (cJSON_IsString(uri) && uri->valuestring) {
            char *callback = nef_callback_uri(ogs_sbi_server_from_stream(stream), res->res_id);

            ogs_assert(callback);
            if (res->pending_notif_uri)
                ogs_free(res->pending_notif_uri);
            res->pending_notif_uri = ogs_strdup(uri->valuestring);
            ogs_assert(res->pending_notif_uri);
            changed = nef_json_replace_string(doc, api->notif_member, callback) || changed;
            ogs_free(callback);
        }
    }

    if (changed) {
        char *text = cJSON_PrintUnformatted(doc);

        ogs_assert(text);
        return text;
    }

    return NULL;
}

static char *nef_location(ogs_sbi_stream_t *stream, const nef_api_t *api, const char *res_id)
{
    ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
    ogs_sbi_header_t h;

    ogs_assert(server);

    memset(&h, 0, sizeof(h));
    h.service.name = (char *)api->nbi_name;
    h.api.version = (char *)OGS_SBI_API_V1;
    h.resource.component[0] = (char *)api->collection;
    h.resource.component[1] = (char *)res_id;

    return ogs_sbi_server_uri(server, &h);
}

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, int status,
        const char *title, const char *detail, const char *cause)
{
    ogs_error("%s [%d]: %s", title, status, detail ? detail : "");
    ogs_assert(true == nef_relay_send_error(stream, status, message, title, detail, cause));
}

/* The JSON object of the body of the request, or NULL after the 400 answer to the AF */
static cJSON *parse_body(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request,
        const nef_api_t *api, bool full)
{
    cJSON *doc = NULL;
    const char *missing = NULL;

    if (!request->http.content || !request->http.content_length) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "No request body",
                api->label, "MANDATORY_IE_MISSING");
        return NULL;
    }

    doc = cJSON_Parse(request->http.content);
    if (!cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The request body is not a JSON object",
                api->label, "MANDATORY_IE_INCORRECT");
        return NULL;
    }

    if (full && (missing = nef_json_missing_member(doc, api->required)) != NULL) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Mandatory attribute missing", missing,
                "MANDATORY_IE_MISSING");
        return NULL;
    }

    return doc;
}

/* The features of the AF become those of the MBSF in \p doc; false after the 400 answer if the AF named something that is none */
static bool translate_features(const nef_api_t *api, cJSON *doc, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message,
        unsigned *bits, bool *named)
{
    if (nef_api_features_to_producer(api, doc, bits, named) < 0) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid supported features", "suppFeat",
                "MANDATORY_IE_INCORRECT");
        return false;
    }

    return true;
}

static void forward(const nef_api_t *api, nef_res_t *res, ogs_sbi_stream_t *stream, const char *method,
        const char *content_type, const char *body)
{
    char *producer_id = res->producer_uri ? nef_uri_last_segment(res->producer_uri) : NULL;
    nef_relay_t relay;

    memset(&relay, 0, sizeof(relay));
    relay.method = method;
    relay.service_name = api->sbi_name;
    relay.resource = api->collection;
    relay.res_id = producer_id;
    relay.content_type = content_type;
    relay.body = body;

    /* the AF has been answered when this fails; a creation leaves nothing behind */
    if (nef_sbi_discover_and_send(api->sbi_service, NULL, nef_relay_build_request, res, stream, &relay) != OGS_OK &&
        !res->producer_uri)
        nef_res_remove(res);

    if (producer_id)
        ogs_free(producer_id);
}

void nef_api_handle_request(const nef_api_t *api, ogs_sbi_stream_t *stream,
        ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *method = message->h.method;
    const char *id = message->h.resource.component[1];
    nef_res_t *res = NULL;
    cJSON *doc = NULL;
    char *mapped = NULL;

    ogs_assert(api);
    ogs_assert(stream);

    /*
     * The AF is checked before anything is relayed; these bodies name no AF, so only a NEF without an AF list serves them.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.5.2.
     */
    if (!nef_af_is_authorized(NULL)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not authorized", api->label, NULL);
        return;
    }

    if (!id) {
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
            unsigned bits = 0;
            bool named = false;

            doc = parse_body(stream, message, request, api, true);
            if (!doc)
                return;
            if (!translate_features(api, doc, stream, message, &bits, &named)) {
                cJSON_Delete(doc);
                return;
            }
            res = nef_res_add(api->kind, NULL, NULL);
            if (!res) {
                cJSON_Delete(doc);
                send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Too many resources",
                        api->label, NULL);
                return;
            }
            res->pending_features = bits;
            res->pending_features_given = named;
            mapped = producer_body(api, res, stream, doc, bits, named);
            cJSON_Delete(doc);
            forward(api, res, stream, OGS_SBI_HTTP_METHOD_POST, OGS_SBI_CONTENT_JSON_TYPE,
                    mapped ? mapped : request->http.content);
            if (mapped)
                cJSON_free(mapped);
        } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
            /*
             * The collection answers with the services the NEF manages, not with all those of the MBSF.
             * Basis: 3GPP TS 29.522 V19.7.0, clause 5.26.2.2.3.1.
             */
            cJSON *array = cJSON_CreateArray();
            char *text = NULL;

            ogs_assert(array);
            ogs_list_for_each(&nef_self()->res_list[api->kind], res) {
                cJSON *item = res->producer_uri && res->body ? cJSON_Parse(res->body) : NULL;

                if (item)
                    cJSON_AddItemToArray(array, item);
            }
            text = cJSON_PrintUnformatted(array);
            ogs_assert(text);
            nef_relay_send(stream, OGS_SBI_HTTP_STATUS_OK, NULL, NULL, text);
            cJSON_free(text);
            cJSON_Delete(array);
        } else {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", method, NULL);
        }
        return;
    }

    res = nef_res_find(api->kind, id);
    if (!res || !res->producer_uri) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not found", message->h.uri, NULL);
        return;
    }

    if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET) || !strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        forward(api, res, stream, method, NULL, NULL);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT) || !strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        bool put = !strcmp(method, OGS_SBI_HTTP_METHOD_PUT);

        unsigned bits = 0;
        bool named = false;

        doc = parse_body(stream, message, request, api, put);
        if (!doc)
            return;
        /* only the PUT carries the representation with the features; a PATCH has none to negotiate */
        if (put && !translate_features(api, doc, stream, message, &bits, &named)) {
            cJSON_Delete(doc);
            return;
        }
        res->pending_features = bits;
        res->pending_features_given = named;
        /* a PUT settles the features of the resource anew, a PATCH is judged by those it has */
        mapped = producer_body(api, res, stream, doc, put ? bits : res->supp_feat, named);
        cJSON_Delete(doc);

        if (res->pending_body)
            ogs_free(res->pending_body);
        res->pending_body = ogs_strdup(request->http.content);
        ogs_assert(res->pending_body);
        forward(api, res, stream, method, put ? OGS_SBI_CONTENT_JSON_TYPE : OGS_SBI_CONTENT_MERGE_PATCH_TYPE,
                mapped ? mapped : request->http.content);
        if (mapped)
            cJSON_free(mapped);
    } else {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", method, NULL);
    }
}

static void handle_success(const nef_api_t *api, nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response,
        const char *content);

/*
 * The body for the AF: that of the producer, with the reference of the API mapped when it names a resource of the NEF, and the
 * notification URI of the AF where the producer holds the one of the NEF.
 */
static char *af_body(const nef_api_t *api, nef_res_t *res, const char *content, bool negotiated_now)
{
    cJSON *doc = NULL;
    char *text = NULL;
    bool changed = false;

    if ((!api->ref_member && !api->notif_member && !api->features) || !content)
        return NULL;

    doc = cJSON_Parse(content);
    if (cJSON_IsObject(doc)) {
        if (api->ref_member)
            changed = nef_json_map_reference(doc, api->ref_member, api->ref_kind, false);
        if (api->notif_member && res->af_notif_uri)
            changed = nef_json_replace_string(doc, api->notif_member, res->af_notif_uri) || changed;
        if (api->features) {
            /*
             * The answer names the features the AF, the NEF and the MBSF all support, in the numbers of the API of the NEF; a POST
             * or a PUT settles them for the resource, and what the AF did not name is not answered.
             * Basis: 3GPP TS 29.500 V19.7.1, clause 6.6.2.
             */
            unsigned effective = 0;
            unsigned bits = negotiated_now ? res->pending_features : res->supp_feat;
            bool given = negotiated_now ? res->pending_features_given : res->supp_feat_given;

            changed = nef_api_features_to_af(api, doc, bits, given, &effective) || changed;
            /* a body that follows the negotiation (a GET, a PATCH) holds what the resource negotiated, the one that settles it what came out of it */
            if (nef_api_strip_ungranted(api, doc, negotiated_now ? effective : res->supp_feat) > 0)
                changed = true;
            if (negotiated_now) {
                res->supp_feat = effective;
                res->supp_feat_given = given;
            }
        }
        if (changed)
            text = cJSON_PrintUnformatted(doc);
    }
    cJSON_Delete(doc);

    return text;
}

void nef_api_handle_response(const nef_api_t *api, nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    bool ok = response->status >= 200 && response->status < 300;
    const char *content = response->http.content_length ? response->http.content : NULL;
    char *mapped = NULL;

    ogs_assert(api);
    ogs_assert(res);
    ogs_assert(response);

    if (!stream) {
        ogs_error("The AF request of the %s has already gone", api->label);
        if (!res->producer_uri)
            nef_res_remove(res);
        return;
    }

    if (!ok) {
        /* a failed creation leaves nothing behind, a failed update leaves the notification URI and the features as they were */
        res->pending_features = 0;
        res->pending_features_given = false;
        if (!res->producer_uri) {
            nef_res_remove(res);
        } else if (res->pending_notif_uri) {
            ogs_free(res->pending_notif_uri);
            res->pending_notif_uri = NULL;
        }
        nef_relay_producer_error(stream, response);
        return;
    }

    if (res->pending_notif_uri) {
        if (res->af_notif_uri)
            ogs_free(res->af_notif_uri);
        res->af_notif_uri = res->pending_notif_uri;
        res->pending_notif_uri = NULL;
    }

    mapped = af_body(api, res, content,
            !strcmp(response->h.method, OGS_SBI_HTTP_METHOD_POST) || !strcmp(response->h.method, OGS_SBI_HTTP_METHOD_PUT));
    res->pending_features = 0;
    res->pending_features_given = false;
    handle_success(api, res, stream, response, mapped ? mapped : content);
    if (mapped)
        cJSON_free(mapped);
}

static void handle_success(const nef_api_t *api, nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response,
        const char *content)
{
    const char *method = response->h.method;
    char *location = NULL;

    if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST)) {
        const char *producer_location = ogs_sbi_header_get(response->http.headers, OGS_SBI_LOCATION);

        if (response->status != OGS_SBI_HTTP_STATUS_CREATED || !producer_location || !content) {
            ogs_error("The %s was not created as TS 29.580 says: status [%d]", api->label, response->status);
            nef_res_remove(res);
            send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the producer",
                    api->label, NULL);
            return;
        }
        res->producer_uri = ogs_strdup(producer_location);
        ogs_assert(res->producer_uri);
        nef_res_set_body(res, content);

        /*
         * The Location names a resource of the NEF with the id the NEF assigned, not the resource of the MBSF.
         * Basis: 3GPP TS 29.522 V19.7.0, clause 5.26.2.2.3.2.
         */
        location = nef_location(stream, api, res->res_id);
        ogs_assert(location);
        nef_relay_send(stream, OGS_SBI_HTTP_STATUS_CREATED, NULL, location, content);
        ogs_free(location);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
        if (content)
            nef_res_set_body(res, content);
        nef_relay_send(stream, response->status, NULL, NULL, content);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT)) {
        nef_res_set_body(res, content ? content : res->pending_body);
        nef_relay_send(stream, response->status, NULL, NULL, content);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        if (content) {
            nef_res_set_body(res, content);
        } else if (res->body && res->pending_body) {
            /* 204: the NEF applies the merge patch to the representation it keeps */
            cJSON *target = cJSON_Parse(res->body), *patch = cJSON_Parse(res->pending_body);

            if (target && patch) {
                char *text = NULL;

                target = nef_json_merge_patch(target, patch);
                text = cJSON_PrintUnformatted(target);
                ogs_assert(text);
                nef_res_set_body(res, text);
                cJSON_free(text);
            }
            cJSON_Delete(target);
            cJSON_Delete(patch);
        }
        nef_relay_send(stream, response->status, NULL, NULL, content);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        nef_res_remove(res);
        nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
        return;
    } else {
        ogs_error("Unexpected method [%s]", method);
        send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the producer", api->label, NULL);
        return;
    }

    if (res->pending_body) {
        ogs_free(res->pending_body);
        res->pending_body = NULL;
    }
}

/*
 * The notification of the MBSF reaches the AF at the URI the AF gave, and the MBSF is answered once the NEF has taken it over.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.6.9.
 */
void nef_api_handle_notification(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    static const char *const required[] = { "mbsIngSessionId", "eventNotifs", NULL };
    const char *id = message->h.resource.component[1];
    nef_res_t *res = NULL;
    cJSON *doc = NULL;
    const char *missing = NULL;
    char *text = NULL;

    ogs_assert(stream);

    if (!message->h.resource.component[0] || strcmp(message->h.resource.component[0], NEF_CALLBACK_RESOURCE_INGEST_STATUS) ||
        !id) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Invalid resource name",
                message->h.resource.component[0], "RESOURCE_URI_STRUCTURE_NOT_FOUND");
        return;
    }
    if (strcmp(message->h.method, OGS_SBI_HTTP_METHOD_POST)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", message->h.method, NULL);
        return;
    }

    res = nef_res_find(NEF_RES_MBS_INGEST_SUBSC, id);
    if (!res || !res->af_notif_uri) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Unknown subscription", id, NULL);
        return;
    }

    doc = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    if (!cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The notification is not a JSON object",
                "MbsUserDataIngSessionStatusNotif", "MANDATORY_IE_INCORRECT");
        return;
    }
    if ((missing = nef_json_missing_member(doc, required)) != NULL) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Mandatory attribute missing", missing,
                "MANDATORY_IE_MISSING");
        return;
    }

    nef_json_map_reference(doc, "mbsIngSessionId", NEF_RES_MBS_INGEST_SESSION, false);
    text = cJSON_PrintUnformatted(doc);
    ogs_assert(text);
    cJSON_Delete(doc);

    if (nef_relay_notify_af(res->af_notif_uri, text))
        ogs_info("Notification of subscription [%s] passed on to the AF at [%s]", id, res->af_notif_uri);
    else
        ogs_error("The notification of subscription [%s] could not be sent to the AF", id);
    cJSON_free(text);

    nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
}
