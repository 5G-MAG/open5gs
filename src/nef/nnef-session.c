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

#include "nnef-request.h"
#include "nnef-session.h"
#include "nnef-tmgi.h"
#include "nnef-pp.h"
#include "sbi-path.h"
#include "nnef-area.h"

#define SESSION_SERVICE OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION
#define PCF_SERVICE "npcf-mbspolicyauth"
#define PCF_RESOURCE "contexts"

/* The steps of an operation on a session that involves the PCF; 0 is an operation that goes to the MB-SMF alone */
enum {
    PH_NONE = 0,
    PH_CREATE_TMGI,         /* the MB-SMF allocates the TMGI of a session the AF did not name */
    PH_CREATE_BSF,          /* the BSF names the PCF that already serves the sessions of a location dependent MBS */
    PH_CREATE_PCF,          /* the PCF authorizes the MBS service information */
    PH_CREATE_MBSMF,        /* the MB-SMF creates the session */
    PH_UPDATE_PCF,
    PH_UPDATE_MBSMF,
    PH_DELETE_PCF,
    PH_DELETE_MBSMF,
};

/* The attributes the MB-SMF API adds to the MbsSession data type; they are not the AF's to set and not the AF's to see */
static const char *const mbsmf_extension[] = { "mbsSecurityContext", "contactPcfInd", "areaSessionPolicyId", NULL };
/* The attributes of the subscription the consumer gives and the producer does not return */
static const char *const subsc_write_only[] = { "notifyUri", "notifyCorrelationId", "nfcInstanceId", NULL };

/* The attributes of the MbsSession that belong to the feature 5MBS2 of the NEF API */
static const char *const session_5mbs2[] = { "associatedSessionId", "nrRedCapUeInfo", NULL };

/* The features of the Nmbsmf_MBSSession API that carry the attributes of the feature 5MBS2 of the NEF API (TS 29.532 clause 6.2.8) */
#define MBSMF_FEAT_MOCNS 0x1
#define MBSMF_FEAT_REDCAP 0x2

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

/*
 * The identifier of the session as the AF gave it (SSM and NID) with the TMGI \p tmgi_text, which the NEF allocated; both name the
 * session of a multicast MBS session. A new object, NULL if there is neither.
 */
static cJSON *session_id_with_tmgi(cJSON *given, const char *tmgi_text)
{
    cJSON *id = cJSON_IsObject(given) ? cJSON_Duplicate(given, 1) : NULL, *tmgi = tmgi_text ? cJSON_Parse(tmgi_text) : NULL;

    if (cJSON_IsObject(tmgi)) {
        if (!id) {
            id = cJSON_CreateObject();
            ogs_assert(id);
        }
        cJSON_DeleteItemFromObjectCaseSensitive(id, "tmgi");
        cJSON_AddItemToObject(id, "tmgi", tmgi);
    } else {
        cJSON_Delete(tmgi);
    }

    return id;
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
 * request to allocate one; the service area as a geographic area or civic address needs a translation the NEF does not have.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
 */
int nef_session_check_create(cJSON *doc, const char **detail, const char **cause)
{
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

    /*
     * The MBS service area is in the attribute of its form; the area of an AF that gives geographical areas or civic addresses has to
     * be one that the table of the operator translates, or no MB-SMF supports it.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
     */
    if (cJSON_GetObjectItemCaseSensitive(session, "mbsServiceArea") && cJSON_GetObjectItemCaseSensitive(session, "extMbsServiceArea"))
        return bad_request("mbsSession.mbsServiceArea", detail, cause, "MANDATORY_IE_INCORRECT");
    item = cJSON_GetObjectItemCaseSensitive(session, "mbsServiceArea");
    if (item && nef_area_form(item) != NEF_AREA_FORM_INTERNAL)
        return bad_request("mbsSession.mbsServiceArea", detail, cause, "MANDATORY_IE_INCORRECT");
    item = cJSON_GetObjectItemCaseSensitive(session, "extMbsServiceArea");
    if (item && nef_area_form(item) != NEF_AREA_FORM_EXTERNAL)
        return bad_request("mbsSession.extMbsServiceArea", detail, cause, "MANDATORY_IE_INCORRECT");
    if (item) {
        cJSON *translated = nef_area_internal(item);

        if (!translated) {
            *detail = "mbsSession.extMbsServiceArea";
            *cause = "MBS_SERVICE_AREA_NOT_SUPPORTED";
            return OGS_SBI_HTTP_STATUS_FORBIDDEN;
        }
        cJSON_Delete(translated);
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

    return (unsigned)(bits & (NEF_SESSION_FEAT_5MBS2 | NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA));
}

char *nef_session_build_create(cJSON *af, const char *callback, const char *tmgi_text, cJSON *pcf)
{
    cJSON *session = cJSON_GetObjectItemCaseSensitive(af, "mbsSession"), *copy = NULL, *doc = NULL, *subsc = NULL;
    cJSON *tmgi = tmgi_text ? cJSON_Parse(tmgi_text) : NULL, *item = NULL;
    char *text = NULL;
    unsigned mbsmf_features = 0;

    if (!cJSON_IsObject(session)) {
        cJSON_Delete(tmgi);
        return NULL;
    }

    copy = cJSON_Duplicate(session, 1);
    ogs_assert(copy);
    strip(copy, mbsmf_extension);
    /*
     * The MB-SMF takes the service area as cells and tracking areas, and the external form is for the N33 interface alone: an area of
     * geographical areas or civic addresses goes as its translation.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
     */
    item = cJSON_GetObjectItemCaseSensitive(copy, "extMbsServiceArea");
    if (item) {
        cJSON *internal = nef_area_internal(item);

        if (internal && !cJSON_GetObjectItemCaseSensitive(copy, "mbsServiceArea"))
            cJSON_AddItemToObject(copy, "mbsServiceArea", internal);
        else
            cJSON_Delete(internal);
        cJSON_DeleteItemFromObjectCaseSensitive(copy, "extMbsServiceArea");
    }
    /*
     * The Associated Session ID and the NR RedCap UE information belong to the feature 5MBS2: they go on, with the features of the
     * MB-SMF API that carry them, when the AF negotiated it, and are dropped when it did not.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
     */
    if (cJSON_IsString(cJSON_GetObjectItemCaseSensitive(af, "suppFeat")) &&
            (nef_session_negotiate(cJSON_GetObjectItemCaseSensitive(af, "suppFeat")->valuestring) & NEF_SESSION_FEAT_5MBS2)) {
        if (cJSON_GetObjectItemCaseSensitive(copy, "associatedSessionId"))
            mbsmf_features |= MBSMF_FEAT_MOCNS;
        if (cJSON_GetObjectItemCaseSensitive(copy, "nrRedCapUeInfo"))
            mbsmf_features |= MBSMF_FEAT_REDCAP;
    } else {
        strip(copy, session_5mbs2);
    }
    if (cJSON_IsObject(tmgi)) {
        cJSON *id = session_id_with_tmgi(cJSON_GetObjectItemCaseSensitive(copy, "mbsSessionId"), tmgi_text);

        cJSON_DeleteItemFromObjectCaseSensitive(copy, "tmgiAllocReq");
        cJSON_DeleteItemFromObjectCaseSensitive(copy, "mbsSessionId");
        cJSON_AddItemToObject(copy, "mbsSessionId", id);
    }
    cJSON_Delete(tmgi);
    item = cJSON_GetObjectItemCaseSensitive(pcf, "areaSessPolId");
    if (cJSON_IsNumber(item))
        cJSON_AddNumberToObject(copy, "areaSessionPolicyId", item->valuedouble);
    item = cJSON_GetObjectItemCaseSensitive(pcf, "contactPcfInd");
    if (cJSON_IsTrue(item))
        cJSON_AddBoolToObject(copy, "contactPcfInd", true);
    subsc = cJSON_GetObjectItemCaseSensitive(copy, "mbsSessionSubsc");
    if (callback && cJSON_IsObject(subsc))
        nef_json_replace_string(subsc, "notifyUri", callback);

    doc = cJSON_CreateObject();
    ogs_assert(doc);
    if (mbsmf_features) {
        char feat[16];

        snprintf(feat, sizeof(feat), "%x", mbsmf_features);
        cJSON_AddStringToObject(doc, "supportedFeatures", feat);
    }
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
char *nef_session_af_create_rsp(const char *producer_body, unsigned features, bool af_named_features, const char *subsc_uri,
        const char *allocated_text, const char *requested_ext_area)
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
    } else if (requested_ext_area) {
        /*
         * Why: an AF that gave its service area as geographical areas or civic addresses is told the reduced area in that form, as
         * the one of the two attributes (never both) that it is allowed to be given over this interface.
         * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.6.
         */
        cJSON *reduced = cJSON_GetObjectItemCaseSensitive(session, "redMbsServArea");
        cJSON *requested = reduced ? cJSON_Parse(requested_ext_area) : NULL, *kept = NULL;

        if (!cJSON_GetObjectItemCaseSensitive(session, "extRedMbsServArea"))
            kept = nef_area_reduced_external(requested, reduced);
        if (kept) {
            cJSON_DeleteItemFromObjectCaseSensitive(session, "redMbsServArea");
            cJSON_AddItemToObject(session, "extRedMbsServArea", kept);
        }
        cJSON_Delete(requested);
    }
    if (!(features & NEF_SESSION_FEAT_5MBS2))
        strip(session, session_5mbs2);
    subsc = cJSON_GetObjectItemCaseSensitive(session, "mbsSessionSubsc");
    if (cJSON_IsObject(subsc)) {
        strip(subsc, subsc_write_only);
        cJSON_DeleteItemFromObjectCaseSensitive(subsc, "mbsSessionSubscUri");
        cJSON_DeleteItemFromObjectCaseSensitive(subsc, "subscriptionId");
        if (subsc_uri) {
            /*
             * Why: the identifier of the subscription resource is given in both attributes that name it, the URI and the identifier,
             * which is the last segment of the URI (the resource is .../mbs-sessions/subscriptions/{subscriptionId}).
             * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
             */
            const char *id = strrchr(subsc_uri, '/');

            cJSON_AddStringToObject(subsc, "mbsSessionSubscUri", subsc_uri);
            if (id && id[1])
                cJSON_AddStringToObject(subsc, "subscriptionId", id + 1);
        }
    }
    if (allocated_text) {
        cJSON *allocated = cJSON_Parse(allocated_text), *member = NULL;

        member = cJSON_GetObjectItemCaseSensitive(allocated, "tmgi");
        if (member && !cJSON_GetObjectItemCaseSensitive(session, "tmgi"))
            cJSON_AddItemToObject(session, "tmgi", cJSON_Duplicate(member, 1));
        member = cJSON_GetObjectItemCaseSensitive(allocated, "expirationTime");
        if (member && !cJSON_GetObjectItemCaseSensitive(session, "expirationTime"))
            cJSON_AddItemToObject(session, "expirationTime", cJSON_Duplicate(member, 1));
        cJSON_Delete(allocated);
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
char *nef_session_af_update_rsp(const char *producer_body, const char *requested_ext_area)
{
    cJSON *rsp = producer_body ? cJSON_Parse(producer_body) : NULL, *session = NULL, *out = NULL, *area = NULL;
    char *text = NULL;

    session = cJSON_GetObjectItemCaseSensitive(rsp, "mbsSession");
    if (cJSON_IsObject(session)) {
        out = cJSON_CreateObject();
        ogs_assert(out);
        area = cJSON_GetObjectItemCaseSensitive(session, "redMbsServArea");
        if (area) {
            /*
             * Why: an AF that gave the service area of its update as geographical areas or civic addresses is told the reduced
             * area in that form, as the one of the two attributes (they are mutually exclusive) that is for that form.
             * Basis: 3GPP TS 29.522 V19.7.0, clause 5.20.5.2.10.
             */
            cJSON *requested = requested_ext_area ? cJSON_Parse(requested_ext_area) : NULL;
            cJSON *kept = requested ? nef_area_reduced_external(requested, area) : NULL;

            if (kept)
                cJSON_AddItemToObject(out, "reducedExtMbsServArea", kept);
            else
                cJSON_AddItemToObject(out, "reducedMbsServArea", cJSON_Duplicate(area, 1));
            cJSON_Delete(requested);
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

char *nef_session_allocated(const char *producer_body)
{
    cJSON *rsp = producer_body ? cJSON_Parse(producer_body) : NULL, *list = cJSON_GetObjectItemCaseSensitive(rsp, "tmgiList");
    cJSON *first = cJSON_IsArray(list) ? cJSON_GetArrayItem(list, 0) : NULL, *out = NULL, *item = NULL;
    char *text = NULL;

    if (cJSON_IsObject(first)) {
        out = cJSON_CreateObject();
        ogs_assert(out);
        cJSON_AddItemToObject(out, "tmgi", cJSON_Duplicate(first, 1));
        item = cJSON_GetObjectItemCaseSensitive(rsp, "expirationTime");
        if (item)
            cJSON_AddItemToObject(out, "expirationTime", cJSON_Duplicate(item, 1));
        text = cJSON_PrintUnformatted(out);
        ogs_assert(text);
        cJSON_Delete(out);
    }
    cJSON_Delete(rsp);

    return text;
}

char *nef_session_build_pcf_ctxt(cJSON *af, const char *tmgi_text)
{
    static const char *const copied[] = { "mbsServInfo", "dnn", "snssai", NULL };
    cJSON *session = cJSON_GetObjectItemCaseSensitive(af, "mbsSession"), *out = NULL, *item = NULL;
    char *text = NULL;
    int i;

    if (!cJSON_IsObject(session))
        return NULL;

    out = cJSON_CreateObject();
    ogs_assert(out);
    item = session_id_with_tmgi(cJSON_GetObjectItemCaseSensitive(session, "mbsSessionId"), tmgi_text);
    if (item)
        cJSON_AddItemToObject(out, "mbsSessionId", item);
    for (i = 0; copied[i]; i++) {
        item = cJSON_GetObjectItemCaseSensitive(session, copied[i]);
        if (item)
            cJSON_AddItemToObject(out, copied[i], cJSON_Duplicate(item, 1));
    }
    /* the Area Session Policy ID is returned to a consumer that supports the feature AreaSessPolicy (feature number 1) */
    if (cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(session, "locationDependent"))) {
        cJSON_AddBoolToObject(out, "reqForLocDepMbs", true);
        cJSON_AddStringToObject(out, "suppFeat", "1");
    }
    text = cJSON_PrintUnformatted(out);
    ogs_assert(text);
    cJSON_Delete(out);

    return text;
}

bool nef_session_is_location_dependent(cJSON *af)
{
    return cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(af, "mbsSession"), "locationDependent"));
}

char *nef_session_bsf_session_id(cJSON *af, const char *tmgi_text)
{
    cJSON *id = session_id_with_tmgi(
            cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(af, "mbsSession"), "mbsSessionId"), tmgi_text);
    char *text = NULL;

    if (id) {
        text = cJSON_PrintUnformatted(id);
        ogs_assert(text);
        cJSON_Delete(id);
    }

    return text;
}

char *nef_session_area_text(const char *body)
{
    cJSON *doc = body ? cJSON_Parse(body) : NULL, *session = cJSON_GetObjectItemCaseSensitive(doc, "mbsSession"), *area = NULL;
    char *text = NULL;

    area = cJSON_GetObjectItemCaseSensitive(session, "mbsServiceArea");
    if (!area || nef_area_form(area) != NEF_AREA_FORM_INTERNAL) {
        area = cJSON_GetObjectItemCaseSensitive(session, "extMbsServiceArea");
        if (area && nef_area_form(area) != NEF_AREA_FORM_EXTERNAL)
            area = NULL;
    }
    if (area)
        text = cJSON_PrintUnformatted(area);
    cJSON_Delete(doc);

    return text;
}

char *nef_session_bsf_pcf_id(const char *answer)
{
    cJSON *doc = answer ? cJSON_Parse(answer) : NULL, *id = NULL;
    char *pcf_id = NULL;

    /* in this release of the BSF API only a single binding is provided in the array */
    if (cJSON_IsArray(doc))
        id = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(doc, 0), "pcfId");
    if (cJSON_IsString(id) && id->valuestring[0]) {
        pcf_id = ogs_strdup(id->valuestring);
        ogs_assert(pcf_id);
    }
    cJSON_Delete(doc);

    return pcf_id;
}

/* Whether \p s is a token of RFC 9110 (clause 5.6.2), which is what a value of the Routing Binding header is */
static bool is_token(const char *s)
{
    if (!s || !*s)
        return false;
    for (; *s; s++) {
        if (!isalnum((unsigned char)*s) && !strchr("!#$%&'*+-.^_`|~", *s))
            return false;
    }

    return true;
}

/*
 * The binding of the BSF answer, as the header of the requests to the PCF: the level it names and the identifiers that level needs.
 * Basis: 3GPP TS 29.513 V19.7.0, clause 8.6.2.2.
 */
char *nef_session_bsf_routing_binding(const char *answer)
{
    cJSON *doc = answer ? cJSON_Parse(answer) : NULL, *binding = cJSON_IsArray(doc) ? cJSON_GetArrayItem(doc, 0) : NULL;
    cJSON *id = cJSON_GetObjectItemCaseSensitive(binding, "pcfId"), *set = cJSON_GetObjectItemCaseSensitive(binding, "pcfSetId"),
          *level = cJSON_GetObjectItemCaseSensitive(binding, "bindLevel");
    const char *inst = cJSON_IsString(id) && is_token(id->valuestring) ? id->valuestring : NULL,
               *set_id = cJSON_IsString(set) && is_token(set->valuestring) ? set->valuestring : NULL;
    char *header = NULL;

    if (cJSON_IsString(level) && !strcmp(level->valuestring, "NF_INSTANCE") && inst)
        header = set_id ? ogs_msprintf("bl=nf-instance; nfinst=%s; nfset=%s", inst, set_id) : ogs_msprintf("bl=nf-instance; nfinst=%s", inst);
    else if (cJSON_IsString(level) && !strcmp(level->valuestring, "NF_SET") && set_id)
        header = ogs_msprintf("bl=nf-set; nfset=%s", set_id);
    cJSON_Delete(doc);

    return header;
}

/*
 * The first Binding Indication of the 3gpp-Sbi-Binding header of an answer, as the Routing Binding Indication of the later requests: the
 * level and the identifiers of the entity, without what a Routing Binding Indication does not have (TS 29.500 V19.7.1 clause 5.2.3.2.5).
 * Basis: 3GPP TS 29.513 V19.7.0, clause 8.6.2.2.
 */
char *nef_session_routing_binding_from(const char *indication)
{
    static const char *names[] = {
        "bl", "nfinst", "nfset", "nfservinst", "nfserviceset", "backupamfinst", "backupnf",
    };
    char *value = NULL;
    const char *end = NULL;
    int i;

    for (; indication && *indication && *indication != ','; indication = end) {
        bool is_quoted = false;
        size_t length;

        indication += strspn(indication, "; \t");
        for (end = indication; *end && (is_quoted || (*end != ';' && *end != ',')); end++)
            if (*end == '"')
                is_quoted = !is_quoted;
        length = strcspn(indication, "=");
        for (i = 0; i < OGS_ARRAY_SIZE(names); i++)
            if (length == strlen(names[i]) && !ogs_strncasecmp(indication, names[i], length))
                break;
        /* the level is the first one */
        if (i == OGS_ARRAY_SIZE(names) || !value != !i)
            continue;
        value = ogs_mstrcatf(value, "%s%.*s", value ? "; " : "", (int)(end - indication), indication);
        ogs_assert(value);
    }
    /* a level needs the entity that it is about */
    if (value && !strchr(value, ';')) {
        ogs_free(value);
        value = NULL;
    }
    return value;
}

/*
 * The PCF may give a Binding Indication in its answer: it is used instead of what the BSF said for the later requests to the PCF.
 * TS 29.513 V19.7.0 clause 8.6.2.2: “This SBA Binding Indication shall then be used instead of any PCF information received from the BSF.”
 */
static void take_pcf_binding(nef_res_t *res, ogs_sbi_response_t *response)
{
    char *binding = nef_session_routing_binding_from(ogs_sbi_header_get(response->http.headers, OGS_SBI_CUSTOM_BINDING));

    if (!binding)
        return;
    if (res->pcf_binding)
        ogs_free(res->pcf_binding);
    res->pcf_binding = binding;
}

/* A token of a JSON Pointer (RFC 6901) as a new string, with ~1 and ~0 undone */
static char *pointer_token(const char *begin, size_t len)
{
    char *token = ogs_malloc(len + 1), *out = token;
    size_t i;

    ogs_assert(token);
    for (i = 0; i < len; i++) {
        if (begin[i] == '~' && i + 1 < len && begin[i + 1] == '1') {
            *out++ = '/';
            i++;
        } else if (begin[i] == '~' && i + 1 < len && begin[i + 1] == '0') {
            *out++ = '~';
            i++;
        } else {
            *out++ = begin[i];
        }
    }
    *out = '\0';

    return token;
}

/* The index that a token of an array names (digits without a leading zero), -1 if it names none */
static int array_index(const char *token)
{
    if (!*token || strlen(token) > 9 || (token[0] == '0' && token[1]) || strspn(token, "0123456789") != strlen(token))
        return -1;

    return atoi(token);
}

static cJSON *child_of(cJSON *node, const char *token)
{
    if (cJSON_IsObject(node))
        return cJSON_GetObjectItemCaseSensitive(node, token);
    if (cJSON_IsArray(node) && array_index(token) >= 0)
        return cJSON_GetArrayItem(node, array_index(token));

    return NULL;
}

/* The value of \p doc that the JSON Pointer \p ptr names; NULL if there is none */
static cJSON *pointer_get(cJSON *doc, const char *ptr)
{
    cJSON *node = doc;

    while (node && *ptr) {
        const char *end = NULL;
        char *token = NULL;

        if (*ptr != '/')
            return NULL;
        end = ptr + 1 + strcspn(ptr + 1, "/");
        token = pointer_token(ptr + 1, end - ptr - 1);
        node = child_of(node, token);
        ogs_free(token);
        ptr = end;
    }

    return node;
}

/* The object or array that holds the value \p ptr names, and the last token of \p ptr as a new string; NULL if \p ptr names the document */
static cJSON *pointer_parent(cJSON *doc, const char *ptr, char **last)
{
    const char *slash = strrchr(ptr, '/');
    char *parent_ptr = NULL;
    cJSON *parent = NULL;

    *last = NULL;
    if (!slash)
        return NULL;
    parent_ptr = ogs_strndup(ptr, slash - ptr);
    ogs_assert(parent_ptr);
    parent = pointer_get(doc, parent_ptr);
    ogs_free(parent_ptr);
    *last = pointer_token(slash + 1, strlen(slash + 1));

    return parent;
}

/* The operation "add" of RFC 6902 clause 4.1, which takes over \p value; false (and \p value freed) where it cannot be done */
static bool patch_add(cJSON *doc, const char *ptr, cJSON *value)
{
    char *last = NULL;
    cJSON *parent = pointer_parent(doc, ptr, &last);
    bool done = false;

    if (cJSON_IsObject(parent)) {
        cJSON_DeleteItemFromObjectCaseSensitive(parent, last);
        done = cJSON_AddItemToObject(parent, last, value);
    } else if (cJSON_IsArray(parent)) {
        int size = cJSON_GetArraySize(parent), at = !strcmp(last, "-") ? size : array_index(last);

        done = at >= 0 && at <= size && cJSON_InsertItemInArray(parent, at, value);
    }
    if (!done)
        cJSON_Delete(value);
    if (last)
        ogs_free(last);

    return done;
}

/* The operation "replace" of RFC 6902 clause 4.3, which takes over \p value; false (and \p value freed) if the target does not exist */
static bool patch_replace(cJSON *doc, const char *ptr, cJSON *value)
{
    char *last = NULL;
    cJSON *parent = pointer_parent(doc, ptr, &last);
    bool done = false;

    if (cJSON_IsObject(parent))
        done = cJSON_ReplaceItemInObjectCaseSensitive(parent, last, value);
    else if (cJSON_IsArray(parent) && array_index(last) >= 0 && array_index(last) < cJSON_GetArraySize(parent))
        done = cJSON_ReplaceItemInArray(parent, array_index(last), value);
    if (!done)
        cJSON_Delete(value);
    if (last)
        ogs_free(last);

    return done;
}

/* The operation "remove" of RFC 6902 clause 4.2; false if the target does not exist */
static bool patch_remove(cJSON *doc, const char *ptr)
{
    char *last = NULL;
    cJSON *parent = pointer_parent(doc, ptr, &last);
    bool done = false;

    if (cJSON_IsObject(parent) && cJSON_GetObjectItemCaseSensitive(parent, last)) {
        cJSON_DeleteItemFromObjectCaseSensitive(parent, last);
        done = true;
    } else if (cJSON_IsArray(parent) && array_index(last) >= 0 && array_index(last) < cJSON_GetArraySize(parent)) {
        cJSON_DeleteItemFromArray(parent, array_index(last));
        done = true;
    }
    if (last)
        ogs_free(last);

    return done;
}

/* What of \p path is below the attribute (a JSON Pointer such as "/mbsServInfo"): the JSON Pointer within it ("" for the attribute itself); NULL if it is not */
static const char *below_attribute(const char *path, const char *attribute)
{
    size_t len = strlen(attribute);

    if (strncmp(path, attribute, len) || (path[len] && path[len] != '/'))
        return NULL;

    return path + len;
}

static const char *below_serv_info(const char *path)
{
    return below_attribute(path, "/mbsServInfo");
}

/* One PatchItem applied to the value \p *doc of the attribute: 0, or what nef_session_pcf_patch() answers when it cannot */
static int apply_patch_item(cJSON **doc, cJSON *item, const char *attribute)
{
    const char *op = cJSON_GetObjectItemCaseSensitive(item, "op")->valuestring;
    const char *at = below_attribute(cJSON_GetObjectItemCaseSensitive(item, "path")->valuestring, attribute), *from = NULL;
    cJSON *value = cJSON_GetObjectItemCaseSensitive(item, "value"), *source = NULL, *target = NULL;
    cJSON *from_item = cJSON_GetObjectItemCaseSensitive(item, "from");
    bool copy = !strcmp(op, "copy"), move = !strcmp(op, "move");

    if (copy || move) {
        from = cJSON_IsString(from_item) ? below_attribute(from_item->valuestring, attribute) : NULL;
        if (!from)
            return cJSON_IsString(from_item) ? NEF_SESSION_PATCH_NOT_SERVED : NEF_SESSION_PATCH_NOT_APPLICABLE;
        source = pointer_get(*doc, from);
        if (!source)
            return NEF_SESSION_PATCH_NOT_APPLICABLE;
        /* the source cannot be moved into itself */
        if (move && (!*from || (!strncmp(at, from, strlen(from)) && (at[strlen(from)] == '/')))) {
            return !*from ? NEF_SESSION_PATCH_NOT_SERVED : NEF_SESSION_PATCH_NOT_APPLICABLE;
        }
        if (move && !strcmp(at, from))
            return 0;
        value = cJSON_Duplicate(source, 1);
        ogs_assert(value);
        if (move && !patch_remove(*doc, from)) {
            cJSON_Delete(value);
            return NEF_SESSION_PATCH_NOT_APPLICABLE;
        }
        if (!*at) {
            cJSON_Delete(value);
            return NEF_SESSION_PATCH_NOT_SERVED;
        }
        return patch_add(*doc, at, value) ? 0 : NEF_SESSION_PATCH_NOT_APPLICABLE;
    }

    if (!strcmp(op, "remove")) {
        if (!*at)
            return NEF_SESSION_PATCH_NOT_SERVED;
        return patch_remove(*doc, at) ? 0 : NEF_SESSION_PATCH_NOT_APPLICABLE;
    }

    if (strcmp(op, "add") && strcmp(op, "replace") && strcmp(op, "test"))
        return NEF_SESSION_PATCH_NOT_APPLICABLE;
    if (!value)
        return NEF_SESSION_PATCH_NOT_APPLICABLE;

    target = pointer_get(*doc, at);
    if (!strcmp(op, "test"))
        return target && ogs_sbi_json_is_equal(target, value) ? 0 : NEF_SESSION_PATCH_NOT_APPLICABLE;

    /* the attribute as a whole is an object, which the whole of the MBS service information is replaced by */
    if (!*at) {
        if (!cJSON_IsObject(value))
            return NEF_SESSION_PATCH_NOT_SERVED;
        cJSON_Delete(*doc);
        *doc = cJSON_Duplicate(value, 1);
        ogs_assert(*doc);
        return 0;
    }

    value = cJSON_Duplicate(value, 1);
    ogs_assert(value);

    return (!strcmp(op, "add") ? patch_add(*doc, at, value) : patch_replace(*doc, at, value)) ? 0 : NEF_SESSION_PATCH_NOT_APPLICABLE;
}

/*
 * The JSON Merge Patch (RFC 7396) that turns \p old into \p now, a new object; NULL if they are the same. What is in \p old and not in
 * \p now is the null of the merge patch, an array or another value that is not an object goes whole.
 */
static cJSON *merge_diff(const cJSON *old, const cJSON *now)
{
    cJSON *out = NULL, *member = NULL, *change = NULL;

    if (!cJSON_IsObject(old) || !cJSON_IsObject(now))
        return ogs_sbi_json_is_equal(old, now) ? NULL : cJSON_Duplicate(now, 1);

    out = cJSON_CreateObject();
    ogs_assert(out);
    cJSON_ArrayForEach(member, old) {
        if (!cJSON_GetObjectItemCaseSensitive(now, member->string))
            cJSON_AddNullToObject(out, member->string);
    }
    cJSON_ArrayForEach(member, now) {
        cJSON *before = cJSON_GetObjectItemCaseSensitive(old, member->string);

        change = before ? merge_diff(before, member) : cJSON_Duplicate(member, 1);
        if (change)
            cJSON_AddItemToObject(out, member->string, change);
    }
    if (!out->child) {
        cJSON_Delete(out);
        return NULL;
    }

    return out;
}

/*
 * The modifications of the MBS service information go to the PCF, which authorizes them and updates the MBS application session
 * context; what the NEF sends is what changes in the representation that the PCF holds, a JSON Merge Patch.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.3.
 */
int nef_session_pcf_patch(cJSON *items, const char *held, char **patch_text, char **new_held)
{
    cJSON *item = NULL, *old = NULL, *now = NULL, *diff = NULL, *out = NULL;
    int rv = 0;

    ogs_assert(patch_text);
    ogs_assert(new_held);
    *patch_text = NULL;
    *new_held = NULL;

    cJSON_ArrayForEach(item, items) {
        cJSON *path = cJSON_GetObjectItemCaseSensitive(item, "path"), *op = cJSON_GetObjectItemCaseSensitive(item, "op");

        if (!cJSON_IsString(path) || !below_serv_info(path->valuestring))
            continue;
        if (!cJSON_IsString(op)) {
            rv = NEF_SESSION_PATCH_NOT_APPLICABLE;
            break;
        }
        if (!now) {
            old = held ? cJSON_Parse(held) : NULL;
            if (!cJSON_IsObject(old)) {
                cJSON_Delete(old);
                old = cJSON_CreateObject();
                ogs_assert(old);
            }
            now = cJSON_Duplicate(old, 1);
            ogs_assert(now);
        }
        rv = apply_patch_item(&now, item, "/mbsServInfo");
        if (rv)
            break;
        rv = 1;
    }

    if (rv > 0) {
        diff = merge_diff(old, now);
        out = cJSON_CreateObject();
        ogs_assert(out);
        cJSON_AddItemToObject(out, "mbsServInfo", diff ? diff : cJSON_CreateObject());
        *patch_text = cJSON_PrintUnformatted(out);
        ogs_assert(*patch_text);
        *new_held = cJSON_PrintUnformatted(now);
        ogs_assert(*new_held);
    }
    cJSON_Delete(out);
    cJSON_Delete(old);
    cJSON_Delete(now);

    return rv;
}

/*
 * A modification of the MBS service area that the AF gives as geographical areas or civic addresses is applied to the area the NEF
 * holds for the AF; the MB-SMF takes the area as cells and tracking areas only, so it is told the translation of the area the
 * modifications result in, in place of the items that name the external area.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.3.
 */
int nef_session_area_patch(cJSON *items, const char *held, char **patch_text, char **new_held)
{
    static const char attribute[] = "/extMbsServiceArea";
    cJSON *item = NULL, *now = NULL, *out = NULL, *replacement = NULL, *internal = NULL;
    bool present = false, placed = false;
    int rv = 0;

    ogs_assert(patch_text);
    ogs_assert(new_held);
    *patch_text = NULL;
    *new_held = NULL;

    cJSON_ArrayForEach(item, items) {
        cJSON *path = cJSON_GetObjectItemCaseSensitive(item, "path"), *op = cJSON_GetObjectItemCaseSensitive(item, "op");
        cJSON *from = cJSON_GetObjectItemCaseSensitive(item, "from"), *value = cJSON_GetObjectItemCaseSensitive(item, "value");
        const char *at = cJSON_IsString(path) ? below_attribute(path->valuestring, attribute) : NULL;

        if (!at) {
            /* what is copied or moved from the area to elsewhere is not served */
            if (cJSON_IsString(from) && below_attribute(from->valuestring, attribute)) {
                rv = NEF_SESSION_PATCH_NOT_SERVED;
                break;
            }
            continue;
        }
        if (!cJSON_IsString(op)) {
            rv = NEF_SESSION_PATCH_NOT_APPLICABLE;
            break;
        }
        if (!now) {
            now = held ? cJSON_Parse(held) : NULL;
            present = cJSON_IsObject(now);
            if (!present) {
                cJSON_Delete(now);
                now = cJSON_CreateObject();
                ogs_assert(now);
            }
        }

        if (!*at && !strcmp(op->valuestring, "remove")) {
            /* the area is removed as a whole */
            if (!present) {
                rv = NEF_SESSION_PATCH_NOT_APPLICABLE;
                break;
            }
            cJSON_Delete(now);
            now = cJSON_CreateObject();
            ogs_assert(now);
            present = false;
        } else if (!*at && (!strcmp(op->valuestring, "add") || !strcmp(op->valuestring, "replace"))) {
            /* the area is given as a whole */
            if (!cJSON_IsObject(value)) {
                rv = NEF_SESSION_PATCH_NOT_APPLICABLE;
                break;
            }
            cJSON_Delete(now);
            now = cJSON_Duplicate(value, 1);
            ogs_assert(now);
            present = true;
        } else {
            rv = apply_patch_item(&now, item, attribute);
            if (rv)
                break;
            present = true;
        }
        rv = 1;
    }

    if (rv > 0) {
        replacement = cJSON_CreateObject();
        ogs_assert(replacement);
        cJSON_AddStringToObject(replacement, "path", "/mbsServiceArea");
        if (!present) {
            cJSON_AddStringToObject(replacement, "op", "remove");
        } else if (nef_area_form(now) != NEF_AREA_FORM_EXTERNAL) {
            rv = NEF_SESSION_PATCH_NOT_APPLICABLE;
        } else {
            internal = nef_area_internal(now);
            if (!internal) {
                rv = NEF_SESSION_PATCH_NOT_SUPPORTED;
            } else {
                cJSON_AddStringToObject(replacement, "op", "add");
                cJSON_AddItemToObject(replacement, "value", internal);
            }
        }
    }

    if (rv > 0) {
        out = cJSON_CreateArray();
        ogs_assert(out);
        /* the items that name the area are one item, at the place of the first of them */
        cJSON_ArrayForEach(item, items) {
            cJSON *path = cJSON_GetObjectItemCaseSensitive(item, "path");

            if (cJSON_IsString(path) && below_attribute(path->valuestring, attribute)) {
                if (!placed) {
                    cJSON_AddItemToArray(out, replacement);
                    replacement = NULL;
                    placed = true;
                }
                continue;
            }
            cJSON_AddItemToArray(out, cJSON_Duplicate(item, 1));
        }
        *patch_text = cJSON_PrintUnformatted(out);
        ogs_assert(*patch_text);
        if (present) {
            *new_held = cJSON_PrintUnformatted(now);
        } else {
            cJSON *null = cJSON_CreateNull();

            ogs_assert(null);
            *new_held = cJSON_PrintUnformatted(null);
            cJSON_Delete(null);
        }
        ogs_assert(*new_held);
    }
    cJSON_Delete(replacement);
    cJSON_Delete(out);
    cJSON_Delete(now);

    return rv;
}

char *nef_session_patch_contact_pcf(const char *patch_text)
{
    cJSON *items = patch_text ? cJSON_Parse(patch_text) : NULL, *item = NULL;
    char *text = NULL;

    if (!cJSON_IsArray(items)) {
        cJSON_Delete(items);
        return NULL;
    }

    item = cJSON_CreateObject();
    ogs_assert(item);
    cJSON_AddStringToObject(item, "op", "add");
    cJSON_AddStringToObject(item, "path", "/contactPcfInd");
    cJSON_AddBoolToObject(item, "value", true);
    cJSON_AddItemToArray(items, item);
    text = cJSON_PrintUnformatted(items);
    ogs_assert(text);
    cJSON_Delete(items);

    return text;
}

/*
 * The PCF and the MB-SMF name some failures as their own APIs do, and the AF is told the one of the API of the NEF that means the same;
 * a cause that the API of the NEF has nothing similar for goes on as it is.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.3.
 */
char *nef_session_af_problem(const char *producer_body)
{
    static const struct {
        const char *producer;
        const char *af;
    } causes[] = {
        { "FILTER_RESTRICTIONS_NOT_RESPECTED", "FILTER_RESTRICTIONS_NOT_OBSERVED" },
        { "UNKNOWN_MBS_SESSION", "MBS_SESSION_CONTEXT_NOT_FOUND" },
        { "MBS_SESSION_POL_AUTH_CTXT_NOT_FOUND", "MBS_SESSION_CONTEXT_NOT_FOUND" },
    };
    cJSON *doc = producer_body ? cJSON_Parse(producer_body) : NULL, *cause = cJSON_GetObjectItemCaseSensitive(doc, "cause");
    char *text = NULL;
    size_t i;

    for (i = 0; cJSON_IsString(cause) && i < OGS_ARRAY_SIZE(causes); i++) {
        if (!strcmp(cause->valuestring, causes[i].producer)) {
            nef_json_replace_string(doc, "cause", causes[i].af);
            text = cJSON_PrintUnformatted(doc);
            ogs_assert(text);
            break;
        }
    }
    cJSON_Delete(doc);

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

/*
 * The subscription made with an MBS session is a resource of the NEF whose representation, as a GET returns it, is the one the AF was
 * answered with: what the MB-SMF confirmed of it in the answer to the creation.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
 */
char *nef_session_subsc_of_creation(const char *af_text, const char *producer_body)
{
    cJSON *rsp = producer_body ? cJSON_Parse(producer_body) : NULL, *wrap = NULL;
    cJSON *theirs = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(rsp, "mbsSession"), "mbsSessionSubsc");
    char *answer = NULL, *text = NULL;

    /* the same as the answer to the subscription made alone, whose subscription the MB-SMF confirmed */
    if (cJSON_IsObject(theirs)) {
        wrap = cJSON_CreateObject();
        ogs_assert(wrap);
        cJSON_AddItemToObject(wrap, "subscription", cJSON_Duplicate(theirs, 1));
        answer = cJSON_PrintUnformatted(wrap);
        ogs_assert(answer);
        cJSON_Delete(wrap);
    }
    cJSON_Delete(rsp);

    text = nef_session_subsc_answer(af_text, answer);
    if (answer)
        cJSON_free(answer);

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
    ogs_assert(true == nef_relay_send_error(stream, status, message, title, detail, cause));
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

/*
 * The MB-SMF is selected for the features that the request carries: MOCNS when it has the Associated Session ID, REDCAP when it has the
 * NR RedCap UE information, each for the MB-SMF to take and pass on.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 6.2.8.
 */
ogs_sbi_discovery_option_t *nef_session_discovery_option(const char *body)
{
    ogs_sbi_discovery_option_t *option = NULL;
    cJSON *doc = body ? cJSON_Parse(body) : NULL;
    cJSON *features = doc ? cJSON_GetObjectItemCaseSensitive(doc, "supportedFeatures") : NULL;
    uint64_t selected = 0;

    if (cJSON_IsString(features) && features->valuestring)
        selected = ogs_uint64_from_string_hexadecimal(features->valuestring) & (MBSMF_FEAT_MOCNS | MBSMF_FEAT_REDCAP);
    if (selected) {
        option = ogs_sbi_discovery_option_new();
        ogs_assert(option);
        /* as the discovery of a request without an option has it */
        OGS_SBI_FEATURES_SET(option->requester_features, OGS_SBI_NNRF_DISC_SERVICE_MAP);
        ogs_sbi_discovery_option_add_service_names(option, OpenAPI_service_name_nmbsmf_mbssession);
        option->supported_features = selected;
    }
    cJSON_Delete(doc);

    return option;
}

/* Send \p method to the MB-SMF for \p res; the resource ids below mbs-sessions are those of the MB-SMF */
static int forward(nef_res_t *res, ogs_sbi_stream_t *stream, const char *method, const char *content_type, const char *body,
        bool subscription)
{
    char *producer_id = res->producer_uri ? nef_uri_last_segment(res->producer_uri) : NULL, *area_text = NULL;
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

    /*
     * The creation of a session with a service area goes to the MB-SMF that serves the whole area, chosen among those the NRF
     * discovers; when none does, the AF is refused.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
     */
    if (!res->producer_uri && !subscription && !strcmp(method, OGS_SBI_HTTP_METHOD_POST))
        area_text = nef_session_area_text(body);
    if (area_text) {
        rv = nef_sbi_discover_for_area(OpenAPI_service_name_nmbsmf_mbssession, nef_session_discovery_option(body), nef_relay_build_request,
                res, stream, &relay, area_text);
        cJSON_free(area_text);
    } else {
        rv = nef_sbi_discover_and_send(OpenAPI_service_name_nmbsmf_mbssession, nef_session_discovery_option(body), nef_relay_build_request,
                res, stream, &relay);
    }

    if (producer_id)
        ogs_free(producer_id);

    return rv;
}

/* Send \p method to the PCF for the context of \p res (the collection when it has none yet) */
static int send_pcf(nef_res_t *res, ogs_sbi_stream_t *stream, const char *method, const char *content_type, const char *body)
{
    char *context_id = res->pcf_uri ? nef_uri_last_segment(res->pcf_uri) : NULL;
    ogs_sbi_discovery_option_t *option = NULL;
    nef_relay_t relay;
    int rv;

    memset(&relay, 0, sizeof(relay));
    relay.method = method;
    relay.service_name = PCF_SERVICE;
    relay.resource = PCF_RESOURCE;
    relay.res_id = context_id;
    relay.content_type = content_type;
    relay.body = body;
    relay.routing_binding = res->pcf_binding;

    /* the PCF the BSF named serves the context of the session, so it is the one every request for the context goes to */
    if (res->pcf_nf_id) {
        option = ogs_sbi_discovery_option_new();
        ogs_assert(option);
        OGS_SBI_FEATURES_SET(option->requester_features, OGS_SBI_NNRF_DISC_SERVICE_MAP);
        ogs_sbi_discovery_option_set_target_nf_instance_id(option, res->pcf_nf_id);
    }
    rv = nef_sbi_discover_and_send(OpenAPI_service_name_npcf_mbspolicyauth, option, nef_relay_build_request, res, stream, &relay);

    if (context_id)
        ogs_free(context_id);

    return rv;
}

/* A request that no AF waits for: its answer is only logged */
static void background(OpenAPI_service_name_e service, ogs_sbi_request_t *(*build)(nef_res_t *res, void *data), void *data)
{
    nef_res_t *bg = nef_res_add(NEF_RES_BG, NULL, NULL);

    if (!bg) {
        ogs_error("No resource for a request to the PCF or the MB-SMF that no AF waits for");
        return;
    }
    if (nef_sbi_discover_and_send(service, NULL, build, bg, NULL, data) != OGS_OK)
        nef_res_remove(bg);
}

/* The TMGI of what the NEF allocated, as JSON text for ogs_free(); NULL if it allocated none */
static char *allocated_tmgi(nef_res_t *res)
{
    cJSON *doc = res->alloc_text ? cJSON_Parse(res->alloc_text) : NULL, *tmgi = cJSON_GetObjectItemCaseSensitive(doc, "tmgi");
    char *text = NULL, *dup = NULL;

    if (tmgi) {
        text = cJSON_PrintUnformatted(tmgi);
        ogs_assert(text);
        dup = ogs_strdup(text);
        ogs_assert(dup);
        cJSON_free(text);
    }
    cJSON_Delete(doc);

    return dup;
}

/* What an operation that failed after the PCF and the MB-SMF had done their part leaves behind is released */
static void rollback_creation(nef_res_t *res)
{
    if (res->pcf_uri || res->alloc_text)
        ogs_info("The creation of the MBS session failed: its context at the PCF [%s] and the TMGI the NEF allocated are released",
                res->pcf_uri ? res->pcf_uri : "none");
    if (res->pcf_uri) {
        char *context_id = nef_uri_last_segment(res->pcf_uri);
        nef_relay_t relay;

        memset(&relay, 0, sizeof(relay));
        relay.method = OGS_SBI_HTTP_METHOD_DELETE;
        relay.service_name = PCF_SERVICE;
        relay.resource = PCF_RESOURCE;
        relay.res_id = context_id;
        relay.routing_binding = res->pcf_binding;
        background(OpenAPI_service_name_npcf_mbspolicyauth, nef_relay_build_request, &relay);
        if (context_id)
            ogs_free(context_id);
    }
    if (res->alloc_text) {
        char *tmgi = allocated_tmgi(res);
        cJSON *list = cJSON_CreateArray(), *item = tmgi ? cJSON_Parse(tmgi) : NULL;

        ogs_assert(list);
        if (item) {
            cJSON_AddItemToArray(list, item);
            background(OpenAPI_service_name_nmbsmf_tmgi, nef_tmgi_build_deallocate, list);
        }
        cJSON_Delete(list);
        if (tmgi)
            ogs_free(tmgi);
    }
}

static void subsc_end_timer_cb(void *data)
{
    ogs_event_t *e = ogs_event_new(NEF_EVT_SUBSC_END);

    ogs_assert(e);
    e->sbi.data = data;
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed in the timer of a subscription that ended");
        ogs_event_free(e);
    }
}

/*
 * [Implementation-defined] Jaime (UPV): after the end of its session, a subscription stays as long as a message may
 * take, because the MB-SMF may notify the last events of the session later.
 * TS 29.532 V19.3.0 clause 5.3.2.8.1: “The StatusNotify service operation shall be used by the MB-SMF to notify a subscribed NF Service Consumer (e.g. NEF, MBSF or AF) about the change in the status of the MBS session”
 */
static void subsc_end(nef_res_t *subsc)
{
    subsc->link_id = 0;
    if (!subsc->timer) {
        subsc->timer = ogs_timer_add(ogs_app()->timer_mgr, subsc_end_timer_cb, OGS_UINT_TO_POINTER(subsc->id));
        ogs_assert(subsc->timer);
    }
    ogs_timer_start(subsc->timer, ogs_local_conf()->time.message.duration);
}

void nef_session_subsc_ended(nef_res_t *subsc)
{
    nef_res_remove(subsc);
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

    rollback_creation(res);
    if (subsc && !subsc->producer_uri)
        nef_res_remove(subsc);
    nef_res_remove(res);
}

void nef_session_drop_creation(nef_res_t *res)
{
    drop_creation(res);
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

/* The callback URI of the NEF for the subscription \p sub, as a new string */
static char *callback_for(ogs_sbi_stream_t *stream, nef_res_t *sub)
{
    char *callback = nef_callback_uri_of(ogs_sbi_server_from_stream(stream), NEF_CALLBACK_RESOURCE_SESSION_STATUS, sub->res_id);

    ogs_assert(callback);

    return callback;
}

/*
 * The NEF requests the allocation of the TMGI of a session the AF did not name from the MB-SMF before it asks the PCF, which needs
 * the identifier of the session.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
 */
static void create_tmgi(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    char *area_text = nef_session_area_text(res->body);
    int rv;

    res->phase = PH_CREATE_TMGI;
    /* the TMGI is allocated by an MB-SMF that serves the area of the session, which is chosen as that of the session is */
    if (area_text) {
        rv = nef_sbi_discover_for_area(OpenAPI_service_name_nmbsmf_tmgi, NULL, nef_tmgi_build_allocate, res, stream,
                (void *)"{\"tmgiNumber\":1}", area_text);
        cJSON_free(area_text);
    } else {
        rv = nef_sbi_discover_and_send(OpenAPI_service_name_nmbsmf_tmgi, NULL, nef_tmgi_build_allocate, res, stream,
                "{\"tmgiNumber\":1}");
    }
    if (rv != OGS_OK)
        drop_creation(res);
}

static void create_mbsmf(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    cJSON *af = res->body ? cJSON_Parse(res->body) : NULL, *pcf = res->pcf_text ? cJSON_Parse(res->pcf_text) : NULL;
    nef_res_t *sub = res->link_id ? nef_res_find_by_id(res->link_id) : NULL;
    char *tmgi = allocated_tmgi(res), *callback = sub ? callback_for(stream, sub) : NULL, *body = NULL;

    body = nef_session_build_create(af, callback, tmgi, pcf);
    cJSON_Delete(af);
    cJSON_Delete(pcf);
    if (callback)
        ogs_free(callback);
    if (tmgi)
        ogs_free(tmgi);
    ogs_assert(body);

    res->phase = PH_CREATE_MBSMF;
    if (forward(res, stream, OGS_SBI_HTTP_METHOD_POST, OGS_SBI_CONTENT_JSON_TYPE, body, false) != OGS_OK)
        drop_creation(res);
    cJSON_free(body);
}

/*
 * The MBS service information the PCF authorized is the AF's, which the PatchItems of a later modification are applied to.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.3.
 */
static void hold_serv_info(nef_res_t *res)
{
    cJSON *af = res->body ? cJSON_Parse(res->body) : NULL;
    cJSON *info = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(af, "mbsSession"), "mbsServInfo");
    char *text = info ? cJSON_PrintUnformatted(info) : NULL;

    if (res->serv_info)
        ogs_free(res->serv_info);
    res->serv_info = text ? ogs_strdup(text) : NULL;
    if (text)
        cJSON_free(text);
    cJSON_Delete(af);
}

/*
 * The PCF authorizes the MBS service information and creates the MBS application session context of the session.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
 */
static void create_pcf_context(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    cJSON *af = res->body ? cJSON_Parse(res->body) : NULL;
    char *tmgi = allocated_tmgi(res), *ctxt = nef_session_build_pcf_ctxt(af, tmgi);

    cJSON_Delete(af);
    if (tmgi)
        ogs_free(tmgi);
    ogs_assert(ctxt);

    res->phase = PH_CREATE_PCF;
    if (send_pcf(res, stream, OGS_SBI_HTTP_METHOD_POST, OGS_SBI_CONTENT_JSON_TYPE, ctxt) != OGS_OK)
        drop_creation(res);
    cJSON_free(ctxt);
}

/* The request to the BSF for the binding of the PCF to an MBS session; \p data is the MBS Session Identifier as JSON text */
static ogs_sbi_request_t *build_bsf_binding(nef_res_t *res, void *data)
{
    ogs_sbi_message_t message;

    (void)res;
    memset(&message, 0, sizeof(message));
    message.h.method = (char *)OGS_SBI_HTTP_METHOD_GET;
    message.h.service.name = OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management);
    message.h.api.version = (char *)OGS_SBI_API_V1;
    message.h.resource.component[0] = (char *)OGS_SBI_RESOURCE_NAME_PCF_MBS_BINDINGS;
    message.param.mbs_session_id = data;

    return ogs_sbi_build_request(&message);
}

/*
 * A session that is part of a location dependent MBS goes to the PCF that already serves the other sessions of that MBS, which the
 * BSF is asked for; with none, or without the BSF, the PCF is discovered at the NRF.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
 */
static void create_pcf(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    cJSON *af = nef_pcf_binding_lookup_enabled() && res->body ? cJSON_Parse(res->body) : NULL;
    char *tmgi = NULL, *id = NULL;

    if (nef_session_is_location_dependent(af)) {
        tmgi = allocated_tmgi(res);
        id = nef_session_bsf_session_id(af, tmgi);
        if (tmgi)
            ogs_free(tmgi);
    }
    cJSON_Delete(af);

    if (!id) {
        create_pcf_context(res, stream);
        return;
    }

    res->phase = PH_CREATE_BSF;
    if (nef_sbi_discover_and_send(OpenAPI_service_name_nbsf_management, NULL, build_bsf_binding, res, stream, id) != OGS_OK)
        drop_creation(res);
    cJSON_free(id);
}

/* The answer of the BSF, which names a PCF or none; the context is created at that PCF or at one of the NRF */
static void bsf_binding_answered(nef_res_t *res, ogs_sbi_stream_t *stream, const char *answer)
{
    res->pcf_nf_id = answer ? nef_session_bsf_pcf_id(answer) : NULL;
    res->pcf_binding = answer ? nef_session_bsf_routing_binding(answer) : NULL;
    if (res->pcf_nf_id)
        ogs_info("The BSF names the PCF [%s] that serves the sessions of the location dependent MBS%s%s", res->pcf_nf_id,
                res->pcf_binding ? ", with the binding " : "", res->pcf_binding ? res->pcf_binding : "");
    else
        ogs_info("The BSF names no PCF for the session, the PCF is discovered at the NRF");
    create_pcf_context(res, stream);
}

bool nef_session_request_timeout(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    if (res->kind != NEF_RES_MBS_SESSION)
        return false;

    if (stream && res->phase == PH_CREATE_BSF) {
        ogs_warn("The BSF did not answer, the PCF of the session is discovered at the NRF");
        bsf_binding_answered(res, stream, NULL);
        return true;
    }

    /* the creation of a session that nothing answered leaves nothing behind, as with an error answer */
    if (!res->producer_uri)
        drop_creation(res);

    return false;
}

static void handle_create(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = request->http.content ? cJSON_Parse(request->http.content) : NULL, *item = NULL, *subsc = NULL;
    nef_res_t *res = NULL, *sub = NULL;
    char *callback = NULL, *body = NULL;
    int status = nef_session_check_create(doc, &detail, &cause);

    if (status && status != OGS_SBI_HTTP_STATUS_FORBIDDEN) {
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
    if (status == OGS_SBI_HTTP_STATUS_FORBIDDEN) {
        /* the only refusal of the check is for the service area that no MB-SMF can support */
        cJSON_Delete(doc);
        nef_area_send_refusal(stream, NEF_AREA_NOT_SUPPORTED, NULL);
        return;
    }

    res = nef_res_add(NEF_RES_MBS_SESSION, NULL, NULL);
    if (!res) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Too many resources", NULL, NULL);
        return;
    }
    set_af_id(res, item->valuestring);
    /* the area as the AF gave it is what its later modifications of the area are applied to */
    item = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsSession"), "extMbsServiceArea");
    if (item) {
        char *text = cJSON_PrintUnformatted(item);

        ogs_assert(text);
        res->ext_area = ogs_strdup(text);
        ogs_assert(res->ext_area);
        cJSON_free(text);
    }
    item = cJSON_GetObjectItemCaseSensitive(doc, "suppFeat");
    if (cJSON_IsString(item)) {
        res->supp_feat = nef_session_negotiate(item->valuestring);
        res->supp_feat_given = true;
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

    /*
     * The NEF decides to ask the PCF to authorize the MBS service information when it has been configured to and the AF gave some;
     * the AF's request is kept until the steps before the creation at the MB-SMF are done.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.2.
     */
    if (nef_policy_authorization_enabled() &&
        cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(doc, "mbsSession"), "mbsServInfo")) {
        cJSON *session = cJSON_GetObjectItemCaseSensitive(doc, "mbsSession");
        bool needs_tmgi = !cJSON_GetObjectItemCaseSensitive(session, "mbsSessionId") ||
                cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(session, "tmgiAllocReq"));

        if (callback)
            ogs_free(callback);
        nef_res_set_body(res, request->http.content);
        cJSON_Delete(doc);
        if (needs_tmgi)
            create_tmgi(res, stream);
        else
            create_pcf(res, stream);
        return;
    }

    body = nef_session_build_create(doc, callback, NULL, NULL);
    ogs_assert(body);
    if (callback)
        ogs_free(callback);
    cJSON_Delete(doc);

    if (forward(res, stream, OGS_SBI_HTTP_METHOD_POST, OGS_SBI_CONTENT_JSON_TYPE, body, false) != OGS_OK)
        drop_creation(res);
    cJSON_free(body);
}

/*
 * The AF names the changes as an array of PatchItem; the items that modify a service area given as geographical areas or civic
 * addresses go to the MB-SMF as the modification of the area they result in, translated to the cells and tracking areas it takes.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.3.
 */
static void handle_update(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    cJSON *doc = request->http.content ? cJSON_Parse(request->http.content) : NULL, *item = NULL;
    const char *content = request->http.content;
    char *mapped = NULL, *area_held = NULL;
    int area_rv;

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
    }

    /* what the MB-SMF accepts of an earlier modification is not pending any longer */
    if (res->pending_ext_area) {
        ogs_free(res->pending_ext_area);
        res->pending_ext_area = NULL;
    }
    area_rv = nef_session_area_patch(doc, res->ext_area, &mapped, &area_held);
    if (area_rv == NEF_SESSION_PATCH_NOT_SERVED) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, "Not implemented", "extMbsServiceArea", NULL);
        return;
    }
    if (area_rv == NEF_SESSION_PATCH_NOT_APPLICABLE) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "The modification of the MBS service area cannot be applied", "extMbsServiceArea", "MANDATORY_IE_INCORRECT");
        return;
    }
    if (area_rv == NEF_SESSION_PATCH_NOT_SUPPORTED) {
        /* the area the modifications result in is one that no MB-SMF can support */
        cJSON_Delete(doc);
        nef_area_send_refusal(stream, NEF_AREA_NOT_SUPPORTED, NULL);
        return;
    }
    if (area_rv > 0) {
        cJSON_Delete(doc);
        doc = cJSON_Parse(mapped);
        ogs_assert(doc);
        content = mapped;
        res->pending_ext_area = ogs_strdup(area_held);
        ogs_assert(res->pending_ext_area);
        cJSON_free(area_held);
    }

    /*
     * The PCF authorizes the new MBS service information before the MB-SMF is asked, when the NEF did so for the creation.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.3.3.
     */
    if (res->pcf_uri) {
        char *patch = NULL, *held = NULL;
        int rv = nef_session_pcf_patch(doc, res->serv_info, &patch, &held);

        if (rv == NEF_SESSION_PATCH_NOT_SERVED || rv == NEF_SESSION_PATCH_NOT_APPLICABLE) {
            cJSON_Delete(doc);
            if (mapped)
                cJSON_free(mapped);
            if (res->pending_ext_area) {
                ogs_free(res->pending_ext_area);
                res->pending_ext_area = NULL;
            }
            if (rv == NEF_SESSION_PATCH_NOT_SERVED)
                send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, "Not implemented", "mbsServInfo", NULL);
            else
                send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        "The modification of the MBS service information cannot be applied", "mbsServInfo", NULL);
            return;
        }
        if (rv > 0) {
            if (res->pending_body)
                ogs_free(res->pending_body);
            res->pending_body = ogs_strdup(content);
            ogs_assert(res->pending_body);
            /* the PCF holds the new MBS service information once it accepts the modification */
            if (res->pending_serv_info)
                ogs_free(res->pending_serv_info);
            res->pending_serv_info = ogs_strdup(held);
            ogs_assert(res->pending_serv_info);
            cJSON_free(held);
            res->phase = PH_UPDATE_PCF;
            send_pcf(res, stream, OGS_SBI_HTTP_METHOD_PATCH, OGS_SBI_CONTENT_MERGE_PATCH_TYPE, patch);
            cJSON_free(patch);
            cJSON_Delete(doc);
            if (mapped)
                cJSON_free(mapped);
            return;
        }
    }
    cJSON_Delete(doc);

    res->phase = PH_NONE;
    forward(res, stream, OGS_SBI_HTTP_METHOD_PATCH, OGS_SBI_CONTENT_PATCH_TYPE, content, false);
    if (mapped)
        cJSON_free(mapped);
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
            nef_relay_send_method_not_allowed(stream, message, "POST");
        break;

    case NEF_SESSION_ROUTE_SESSION:
        res = nef_res_find(NEF_RES_MBS_SESSION, seg1);
        if (strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) && strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
            nef_relay_send_method_not_allowed(stream, message, "PATCH, DELETE");
        } else if (!res || !res->producer_uri) {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not found", message->h.uri, "MBS_SESSION_CONTEXT_NOT_FOUND");
        } else if (authorized(res, stream, message)) {
            if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
                handle_update(res, stream, message, request);
            } else if (res->pcf_uri) {
                /* the MBS application session context goes first, as the NEF created it first */
                res->phase = PH_DELETE_PCF;
                send_pcf(res, stream, OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL);
            } else {
                res->phase = PH_NONE;
                forward(res, stream, OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL, false);
            }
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
            nef_relay_send_method_not_allowed(stream, message, "GET, POST");
        }
        break;

    case NEF_SESSION_ROUTE_SUBSC:
        res = nef_res_find(NEF_RES_MBS_SESSION_SUBSC, seg2);
        if (strcmp(method, OGS_SBI_HTTP_METHOD_GET) && strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
            nef_relay_send_method_not_allowed(stream, message, "GET, DELETE");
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
        nef_pp_handle_request(stream, message, request);
        break;

    default:
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Invalid resource name",
                message->h.resource.component[0], "RESOURCE_URI_STRUCTURE_NOT_FOUND");
        break;
    }
}

static void handle_session_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response, const char *content)
{
    const char *method = response->h.method;

    res->phase = PH_NONE;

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
            char *stored = nef_session_subsc_of_creation(sub->body, content);

            sub->producer_uri = ogs_strdup(subsc_uri->valuestring);
            ogs_assert(sub->producer_uri);
            subsc_location = nef_uri_of(stream, sub->res_id, true);
            /* what a GET returns for the subscription is what the MB-SMF confirmed of it */
            if (stored) {
                nef_res_set_body(sub, stored);
                cJSON_free(stored);
            }
        } else if (sub) {
            ogs_error("The MB-SMF returned no URI for the subscription of the MBS session creation");
            nef_res_remove(sub);
            res->link_id = 0;
            sub = NULL;
        }

        af_body = nef_session_af_create_rsp(content, res->supp_feat, res->supp_feat_given, subsc_location, res->alloc_text,
                res->ext_area);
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

        /* the AF's request and what the first steps returned are no longer needed, and nothing is left to roll back */
        nef_res_set_body(res, NULL);
        if (res->alloc_text) {
            ogs_free(res->alloc_text);
            res->alloc_text = NULL;
        }
        if (res->pcf_text) {
            ogs_free(res->pcf_text);
            res->pcf_text = NULL;
        }
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        /* the area of the update in the external form is what the reduced area is told in, if the AF gave it in that form */
        char *af_body = response->status == OGS_SBI_HTTP_STATUS_OK && (res->supp_feat & NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA) ?
                nef_session_af_update_rsp(content, res->pending_ext_area && strcmp(res->pending_ext_area, "null") ?
                        res->pending_ext_area : NULL) : NULL;

        /* the MB-SMF holds the new service area, which is what the next modification of it is applied to */
        if (res->pending_ext_area) {
            if (res->ext_area)
                ogs_free(res->ext_area);
            res->ext_area = NULL;
            if (!strcmp(res->pending_ext_area, "null"))
                ogs_free(res->pending_ext_area);
            else
                res->ext_area = res->pending_ext_area;
            res->pending_ext_area = NULL;
        }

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
            subsc_end(sub);
        res->link_id = 0;
        nef_res_remove(res);
        nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
        return;
    } else {
        ogs_error("Unexpected method [%s]", method);
        send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the MB-SMF", "MBS session", NULL);
    }

    if (res->pending_body) {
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

/* The answer of the PCF or the MB-SMF to the AF; the causes they name as their own APIs do are those of the API of the NEF */
static void relay_error(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    char *mapped = response->http.content ? nef_session_af_problem(response->http.content) : NULL;

    if (mapped) {
        nef_relay_send(stream, response->status, OGS_SBI_CONTENT_PROBLEM_TYPE, NULL, mapped);
        cJSON_free(mapped);
    } else {
        nef_relay_producer_error(stream, response);
    }
}

static void bad_answer(nef_res_t *res, ogs_sbi_stream_t *stream, const char *what)
{
    ogs_error("The answer to the %s is not as the specification says", what);
    send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the PCF or the MB-SMF", what, NULL);
    (void)res;
}

void nef_session_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    bool ok = response->status >= 200 && response->status < 300;
    const char *content = response->http.content_length ? response->http.content : NULL;
    const char *location = ogs_sbi_header_get(response->http.headers, OGS_SBI_LOCATION);

    ogs_assert(res);
    ogs_assert(response);

    if (res->kind == NEF_RES_BG) {
        if (!ok)
            ogs_error("The clean-up request of the NEF was refused: status [%d]", response->status);
        nef_res_remove(res);
        return;
    }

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

    if (res->kind == NEF_RES_MBS_SESSION && res->phase == PH_CREATE_BSF) {
        /* what the BSF answers does not fail the creation: without a PCF it names, the PCF is the one the NRF discovers */
        bsf_binding_answered(res, stream, ok ? content : NULL);
        return;
    }

    if (!ok) {
        /* a failed creation leaves nothing behind; the error of the MB-SMF, with its cause, is the answer to the AF */
        relay_error(stream, response);
        if (!res->producer_uri) {
            if (res->kind == NEF_RES_MBS_SESSION)
                drop_creation(res);
            else
                nef_res_remove(res);
        } else if (res->kind == NEF_RES_MBS_SESSION) {
            if (res->pending_body) {
                ogs_free(res->pending_body);
                res->pending_body = NULL;
            }
            if (res->pending_serv_info) {
                ogs_free(res->pending_serv_info);
                res->pending_serv_info = NULL;
            }
            if (res->pending_ext_area) {
                ogs_free(res->pending_ext_area);
                res->pending_ext_area = NULL;
            }
            res->phase = PH_NONE;
        }
        return;
    }

    if (res->kind != NEF_RES_MBS_SESSION) {
        handle_subsc_response(res, stream, response, content);
        return;
    }

    switch (res->phase) {
    case PH_CREATE_TMGI:
        res->alloc_text = content ? nef_session_allocated(content) : NULL;
        if (!res->alloc_text) {
            drop_creation(res);
            bad_answer(res, stream, "TMGI allocation");
            return;
        }
        {
            /* the text is the NEF's own from here on, in the allocator of the context */
            char *own = ogs_strdup(res->alloc_text);

            cJSON_free(res->alloc_text);
            res->alloc_text = own;
        }
        create_pcf(res, stream);
        break;

    case PH_CREATE_PCF:
        if (!location || !content) {
            drop_creation(res);
            bad_answer(res, stream, "MBS application session context creation");
            return;
        }
        res->pcf_uri = ogs_strdup(location);
        res->pcf_text = ogs_strdup(content);
        ogs_assert(res->pcf_uri && res->pcf_text);
        take_pcf_binding(res, response);
        hold_serv_info(res);
        create_mbsmf(res, stream);
        break;

    case PH_UPDATE_PCF: {
        /* the PCF asks for the MB-SMF to contact it when the policies changed; the MB-SMF is told within the modifications */
        cJSON *rsp = content ? cJSON_Parse(content) : NULL;
        char *body = cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(rsp, "contactPcfInd")) ?
                nef_session_patch_contact_pcf(res->pending_body) : NULL;

        take_pcf_binding(res, response);
        /* the PCF holds the new MBS service information, which is what the next modification is applied to */
        if (res->pending_serv_info) {
            if (res->serv_info)
                ogs_free(res->serv_info);
            res->serv_info = res->pending_serv_info;
            res->pending_serv_info = NULL;
        }
        cJSON_Delete(rsp);
        res->phase = PH_UPDATE_MBSMF;
        forward(res, stream, OGS_SBI_HTTP_METHOD_PATCH, OGS_SBI_CONTENT_PATCH_TYPE, body ? body : res->pending_body, false);
        if (body)
            cJSON_free(body);
        break;
    }

    case PH_DELETE_PCF:
        if (res->pcf_uri) {
            ogs_free(res->pcf_uri);
            res->pcf_uri = NULL;
        }
        res->phase = PH_DELETE_MBSMF;
        forward(res, stream, OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL, false);
        break;

    default:
        handle_session_response(res, stream, response, content);
        break;
    }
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
                message->h.resource.component[0], "RESOURCE_URI_STRUCTURE_NOT_FOUND");
        return;
    }
    if (strcmp(message->h.method, OGS_SBI_HTTP_METHOD_POST)) {
        nef_relay_send_method_not_allowed(stream, message, "POST");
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
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The notification has no eventList", "eventList",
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
