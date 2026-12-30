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
#include "nnef-groupmsg.h"
#include "event.h"
#include "nnef-relay-api.h"
#include "nnef-area.h"
#include "sbi-path.h"

#define US_SERVICE "nmbsf-mbs-us"
#define US_RESOURCE NEF_RESOURCE_NAME_MBS_USER_SERVICES
#define ING_SERVICE "nmbsf-mbs-ud-ingest"
#define ING_RESOURCE NEF_RESOURCE_NAME_SESSIONS
#define SUBSC_RESOURCE NEF_RESOURCE_NAME_STATUS_SUBSCRIPTIONS

/* The key of the one MBS Distribution Session of the ingest session of a delivery; any unique string will do */
#define DIST_KEY "NEF_GROUP_MSG"

/* The steps of an operation on a delivery that goes through the MBSF; the AF waits for all but the rollback */
enum {
    GM_NONE = 0,
    GM_CREATE_US,
    GM_CREATE_ING,
    GM_PUSH,                /* the object goes to the MBSTF (HTTP PUT), the answer comes from the MBSTF */
    GM_CREATE_SUB,
    GM_CREATE_WAIT,         /* the MBSF is establishing a delivery that starts now: the AF waits for its announcement, no request is out */
    GM_CREATE_ANN,
    GM_UPDATE_ING,
    GM_DELETE_PUSH,         /* the pushed object is cancelled at the MBSTF (HTTP DELETE), the answer comes from the MBSTF */
    GM_DELETE_ING,
    GM_DELETE_US,
    GM_ROLLBACK_ING,
    GM_ROLLBACK_US,
};

/* Attributes only the NEF puts into a representation: they are never taken from the AF */
static const char *const response_only[] = { "afId", "delStatus", "mbsUserServAnmt", "servAreaWithoutMbs", NULL };

static const char *const create_required[] = { "extGroupId", "payload", "mbsServArea", "startTime", "endTime", "notifUri", NULL };

/* The events of the ingest session that tell the delivery failed, and those that tell it ended */
static const char *const failure_events[] = {
    "DIST_SESS_SERV_MNGT_FAILURE", "DIST_SESS_POL_CRTL_FAILURE", "DATA_INGEST_FAILURE", "DIST_SESS_EST_FAILURE", NULL
};
static const char *const end_events[] = { "USER_DATA_ING_SESS_TERMINATED", "SESSION_TERMINATED", NULL };

static cJSON *item(cJSON *doc, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(doc, name);
}

static bool in_list(const char *const list[], const char *name)
{
    int i;

    for (i = 0; name && list[i]; i++) {
        if (!strcmp(list[i], name))
            return true;
    }

    return false;
}

static int bad_request(const char *name, const char **detail, const char **cause, const char *why)
{
    *detail = name;
    *cause = why;

    return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
}

nef_gm_route_e nef_gm_route(const char *seg0, const char *seg1, const char *seg2)
{
    if (!seg0 || strcmp(seg0, NEF_RESOURCE_NAME_DELIVERIES) || seg2)
        return NEF_GM_ROUTE_NONE;

    return seg1 ? NEF_GM_ROUTE_DELIVERY : NEF_GM_ROUTE_DELIVERIES;
}

static bool is_time(cJSON *value)
{
    ogs_time_t t;

    return cJSON_IsString(value) && ogs_sbi_time_from_string(&t, value->valuestring);
}

static bool is_bytes(cJSON *value)
{
    return cJSON_IsString(value) && ogs_base64_decoded_size(value->valuestring) >= 0;
}

/* The checks the create and the patch have in common, for the attributes \p doc has */
static int check_attributes(cJSON *doc, const char **detail, const char **cause)
{
    cJSON *v = NULL;

    if ((v = item(doc, "extGroupId")) && !cJSON_IsString(v))
        return bad_request("extGroupId", detail, cause, "MANDATORY_IE_INCORRECT");
    if ((v = item(doc, "payload")) && !is_bytes(v))
        return bad_request("payload", detail, cause, "MANDATORY_IE_INCORRECT");
    if ((v = item(doc, "startTime")) && !is_time(v))
        return bad_request("startTime", detail, cause, "MANDATORY_IE_INCORRECT");
    if ((v = item(doc, "endTime")) && !is_time(v))
        return bad_request("endTime", detail, cause, "MANDATORY_IE_INCORRECT");
    if ((v = item(doc, "notifUri")) && !cJSON_IsString(v))
        return bad_request("notifUri", detail, cause, "MANDATORY_IE_INCORRECT");
    if ((v = item(doc, "afId")) && !cJSON_IsString(v))
        return bad_request("afId", detail, cause, "MANDATORY_IE_INCORRECT");
    if ((v = item(doc, "suppFeat")) && !cJSON_IsString(v))
        return bad_request("suppFeat", detail, cause, "MANDATORY_IE_INCORRECT");

    if ((v = item(doc, "mbsServArea"))) {
        /* an area of either form, MbsServiceArea or ExternalMbsServiceArea: the translation of the second is checked with the AF */
        if (nef_area_form(v) == NEF_AREA_FORM_INVALID)
            return bad_request("mbsServArea", detail, cause, "MANDATORY_IE_INCORRECT");
    }

    /*
     * The NR RedCap UE information is the NrRedCapUeInfo of TS 29.571, a string; the MBSF is given it with the feature 5MBS2.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.5.2.3.
     */
    if ((v = item(doc, "nrRedCapUeInfo")) && !cJSON_IsString(v))
        return bad_request("nrRedCapUeInfo", detail, cause, "MANDATORY_IE_INCORRECT");

    return 0;
}

/*
 * A delivery is requested with the attributes of MbsGroupMsgDel that are mandatory.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.5.2.3.
 */
int nef_gm_check_create(cJSON *doc, const char **detail, const char **cause)
{
    const char *missing = NULL;

    ogs_assert(detail);
    ogs_assert(cause);
    *detail = NULL;
    *cause = NULL;

    if (!cJSON_IsObject(doc))
        return bad_request("MbsGroupMsgDel", detail, cause, "MANDATORY_IE_INCORRECT");
    missing = nef_json_missing_member(doc, create_required);
    if (missing)
        return bad_request(missing, detail, cause, "MANDATORY_IE_MISSING");

    return check_attributes(doc, detail, cause);
}

/*
 * A modification names the attributes that change; none of them is removed, as they are all mandatory in the representation.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.5.2.5.
 */
int nef_gm_check_patch(cJSON *doc, const char **detail, const char **cause)
{
    static const char *const patchable[] = { "payload", "mbsServArea", "startTime", "endTime", "notifUri", "nrRedCapUeInfo", NULL };
    cJSON *member = NULL;

    ogs_assert(detail);
    ogs_assert(cause);
    *detail = NULL;
    *cause = NULL;

    if (!cJSON_IsObject(doc))
        return bad_request("MbsGroupMsgDelPatch", detail, cause, "MANDATORY_IE_INCORRECT");
    cJSON_ArrayForEach(member, doc) {
        if (cJSON_IsNull(member) && in_list(patchable, member->string))
            return bad_request(member->string, detail, cause, "MANDATORY_IE_INCORRECT");
    }

    return check_attributes(doc, detail, cause);
}

/*
 * The area the AF gives in the form of geographical areas or civic addresses is translated to TAIs and cells for the MBSF; an area
 * that the table of the NEF cannot translate is an MBS Service Area that the core network does not support.
 * Basis: 3GPP TS 29.522 V19.7.0, clauses 4.4.29.7.2 and 5.29.7.3.
 */
int nef_gm_check_area(cJSON *doc, const char **detail, const char **cause)
{
    cJSON *area = item(doc, "mbsServArea"), *internal = NULL;

    ogs_assert(detail);
    ogs_assert(cause);
    *detail = NULL;
    *cause = NULL;

    if (!area)
        return 0;
    internal = nef_area_internal(area);
    if (!internal) {
        *detail = "mbsServArea";
        *cause = "MBS_SERVICE_AREA_NOT_SUPPORTED";
        return OGS_SBI_HTTP_STATUS_FORBIDDEN;
    }
    cJSON_Delete(internal);

    return 0;
}

/* The new area of a modification replaces the former as a whole, so the former is not merged with it member by member */
char *nef_gm_stored_patched(const char *stored_text, cJSON *patch)
{
    cJSON *stored = cJSON_Parse(stored_text);
    char *text = NULL;

    ogs_assert(stored);
    if (item(patch, "mbsServArea") && cJSON_IsObject(item(patch, "mbsServArea")))
        cJSON_DeleteItemFromObjectCaseSensitive(stored, "mbsServArea");
    stored = nef_json_merge_patch(stored, patch);
    text = cJSON_PrintUnformatted(stored);
    ogs_assert(text);
    cJSON_Delete(stored);

    return text;
}

static char *print(cJSON *doc)
{
    char *text = cJSON_PrintUnformatted(doc);

    ogs_assert(text);

    return text;
}

/*
 * The API has no feature, so what the AF named is answered as none supported.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.6.
 */
char *nef_gm_stored(cJSON *af)
{
    cJSON *copy = cJSON_Duplicate(af, 1);
    char *text = NULL;
    int i;

    ogs_assert(copy);
    for (i = 0; response_only[i]; i++)
        cJSON_DeleteItemFromObjectCaseSensitive(copy, response_only[i]);
    if (item(copy, "suppFeat"))
        cJSON_ReplaceItemInObjectCaseSensitive(copy, "suppFeat", cJSON_CreateString("0"));
    text = print(copy);
    cJSON_Delete(copy);

    return text;
}

/*
 * The representation of the created resource carries the announcement of the MBS User Service when the MBSF returned one, and the
 * response to a creation or a modification the service area without MBS capability when there is some.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.5.2.3.
 */
char *nef_gm_af_representation_with(const char *stored_text, const char *ingest_text, const char *unserved_text)
{
    cJSON *doc = cJSON_Parse(stored_text), *ingest = ingest_text ? cJSON_Parse(ingest_text) : NULL, *anmt = NULL, *unserved = NULL;
    char *text = NULL;

    ogs_assert(doc);
    anmt = item(ingest, "mbsUserServiceAnmt");
    if (cJSON_IsObject(anmt))
        cJSON_AddItemToObject(doc, "mbsUserServAnmt", cJSON_Duplicate(anmt, 1));
    unserved = unserved_text ? cJSON_Parse(unserved_text) : NULL;
    if (cJSON_IsObject(unserved))
        cJSON_AddItemToObject(doc, "servAreaWithoutMbs", unserved);
    else
        cJSON_Delete(unserved);
    text = print(doc);
    cJSON_Delete(doc);
    cJSON_Delete(ingest);

    return text;
}

char *nef_gm_af_representation(const char *stored_text, const char *ingest_text)
{
    return nef_gm_af_representation_with(stored_text, ingest_text, NULL);
}

/*
 * The service area without MBS capability is what of the area the AF asked for the MBSF did not retain: the MB-SMF accepted the
 * area only in part and the MBSF answered the reduced area it retained for the distribution session of the delivery. The
 * specification gives no other way to derive it.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.5.2.3.
 */
char *nef_gm_area_without_mbs(const char *patch_text, const char *mbsf_answer)
{
    cJSON *patch = patch_text ? cJSON_Parse(patch_text) : NULL, *answer = mbsf_answer ? cJSON_Parse(mbsf_answer) : NULL;
    cJSON *reduced = item(item(answer, "redMbsServAreaInfo"), DIST_KEY), *without = NULL, *part = NULL, *left = NULL;
    char *text = NULL;

    if (cJSON_IsObject(reduced) && item(patch, "mbsServArea"))
        without = nef_area_internal(item(patch, "mbsServArea"));
    if (without && !cJSON_IsObject(item(reduced, "reducedMbsServArea")) && !cJSON_IsArray(item(reduced, "reducedMbsServAreas"))) {
        /* the answer names no area that was retained */
        cJSON_Delete(without);
        without = NULL;
    }
    if (without) {
        left = nef_area_subtract(without, item(reduced, "reducedMbsServArea"));
        cJSON_Delete(without);
        without = left;
        cJSON_ArrayForEach(part, item(reduced, "reducedMbsServAreas")) {
            if (!without)
                break;
            left = nef_area_subtract(without, part);
            cJSON_Delete(without);
            without = left;
        }
    }
    if (without) {
        text = print(without);
        cJSON_Delete(without);
    }
    cJSON_Delete(patch);
    cJSON_Delete(answer);

    return text;
}

/*
 * The MBS User Service of a group message is a broadcast service (the message goes out over a broadcast MBS session); the
 * attributes the request does not carry come from the configuration of the NEF.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 6.15.
 */
char *nef_gm_build_user_service(const nef_group_msg_conf_t *conf, const char *ext_group_id)
{
    cJSON *doc = cJSON_CreateObject(), *ids = cJSON_CreateArray(), *modes = cJSON_CreateArray(), *descs = cJSON_CreateArray(),
          *desc = cJSON_CreateObject();
    char *id = ogs_msprintf("%s%s", conf->service_id_prefix, ext_group_id), *text = NULL;
    int i;

    ogs_assert(doc && ids && modes && descs && desc && id);
    cJSON_AddItemToArray(ids, cJSON_CreateString(id));
    ogs_free(id);
    cJSON_AddItemToObject(doc, "extServiceIds", ids);
    cJSON_AddStringToObject(doc, "servType", "BROADCAST");
    cJSON_AddStringToObject(doc, "servClass", conf->service_class);
    for (i = 0; i < conf->num_ann_modes; i++)
        cJSON_AddItemToArray(modes, cJSON_CreateString(conf->ann_modes[i]));
    cJSON_AddItemToObject(doc, "servAnnModes", modes);
    cJSON_AddStringToObject(desc, "language", conf->service_language);
    cJSON_AddStringToObject(desc, "servName", conf->service_name);
    cJSON_AddItemToArray(descs, desc);
    cJSON_AddItemToObject(doc, "servNameDescs", descs);
    text = print(doc);
    cJSON_Delete(doc);

    return text;
}

const char *nef_gm_dist_key(void)
{
    return DIST_KEY;
}

unsigned nef_gm_mbsf_features(const char *ingest_text)
{
    cJSON *ingest = ingest_text ? cJSON_Parse(ingest_text) : NULL, *feat = item(ingest, "suppFeat");
    unsigned features = 0;

    if (cJSON_IsString(feat) && feat->valuestring[0])
        features = (unsigned)ogs_uint64_from_string_hexadecimal(feat->valuestring);
    cJSON_Delete(ingest);

    return features;
}

/*
 * The MBSF returns the announcement of the MBS User Service in the response to a modification of the ingest session, once all of its
 * distribution sessions are ESTABLISHED or ACTIVE, and when the PASSED_BACK announcement mode is provisioned for the user service.
 * Basis: 3GPP TS 29.580 V19.6.0, clause 6.2.6.2.2.
 */
bool nef_gm_announcement_due(const nef_group_msg_conf_t *conf, const char *ingest_text)
{
    cJSON *ingest = ingest_text ? cJSON_Parse(ingest_text) : NULL, *infos = item(ingest, "mbsDisSessInfos"), *info = NULL, *state = NULL;
    bool passed_back = false, due = false;
    int i, n = 0;

    for (i = 0; i < conf->num_ann_modes; i++) {
        if (!strcmp(conf->ann_modes[i], "PASSED_BACK"))
            passed_back = true;
    }
    if (passed_back && cJSON_IsObject(infos) && !item(ingest, "mbsUserServiceAnmt")) {
        due = true;
        cJSON_ArrayForEach(info, infos) {
            state = item(info, "mbsDistSessState");
            if (!cJSON_IsString(state) || (strcmp(state->valuestring, "ESTABLISHED") && strcmp(state->valuestring, "ACTIVE")))
                due = false;
            n++;
        }
        if (!n)
            due = false;
    }
    cJSON_Delete(ingest);

    return due;
}

/*
 * A delivery whose start time is not in the future is established by the MBSF at once, and the AF is told what the MBSF announces
 * when it has. The NEF waits for that when the PASSED_BACK mode is provisioned and the distribution sessions are not ESTABLISHED yet
 * (all INACTIVE, or the MBSF says nothing of their state): a delivery that starts later is established by the MBSF shortly before
 * its start, which no answer to the AF can wait for. The delivery is left at the start time the AF gave.
 * Basis: 3GPP TS 26.502 V19.6.0, clause 4.6.1.
 */
bool nef_gm_announcement_awaited(const nef_group_msg_conf_t *conf, const char *ingest_text, const char *stored_text, ogs_time_t now)
{
    cJSON *ingest = ingest_text ? cJSON_Parse(ingest_text) : NULL, *infos = item(ingest, "mbsDisSessInfos"), *info = NULL;
    cJSON *stored = stored_text ? cJSON_Parse(stored_text) : NULL, *start = item(stored, "startTime");
    bool passed_back = false, awaited = false;
    ogs_time_t at;
    int i;

    for (i = 0; i < conf->num_ann_modes; i++) {
        if (!strcmp(conf->ann_modes[i], "PASSED_BACK"))
            passed_back = true;
    }
    if (conf->ann_wait_ms > 0 && passed_back && cJSON_IsObject(infos) && cJSON_GetArraySize(infos) > 0 &&
            !item(ingest, "mbsUserServiceAnmt") && cJSON_IsString(start) && ogs_sbi_time_from_string(&at, start->valuestring) &&
            at <= now) {
        awaited = true;
        cJSON_ArrayForEach(info, infos) {
            cJSON *state = item(info, "mbsDistSessState");

            if (cJSON_IsString(state) && strcmp(state->valuestring, "INACTIVE"))
                awaited = false;
        }
    }
    cJSON_Delete(ingest);
    cJSON_Delete(stored);

    return awaited;
}

/* A modification of the ingest session that changes nothing: it states the active period of the delivery again */
char *nef_gm_build_announcement_request(const char *stored_text)
{
    cJSON *stored = cJSON_Parse(stored_text), *patch = cJSON_CreateObject();
    char *text = NULL;

    ogs_assert(stored && patch);
    cJSON_AddStringToObject(patch, "startTime", item(stored, "startTime")->valuestring);
    text = nef_gm_build_ingest_patch(&nef_self()->group_msg, patch, stored_text);
    cJSON_Delete(patch);
    cJSON_Delete(stored);

    return text;
}

char *nef_gm_with_announcement(const char *ingest_text, const char *response_text)
{
    cJSON *response = response_text ? cJSON_Parse(response_text) : NULL, *anmt = item(response, "mbsUserServiceAnmt"), *ingest = NULL;
    char *text = NULL;

    if (cJSON_IsObject(anmt)) {
        ingest = ingest_text ? cJSON_Parse(ingest_text) : NULL;
        if (!cJSON_IsObject(ingest)) {
            cJSON_Delete(ingest);
            ingest = cJSON_CreateObject();
            ogs_assert(ingest);
        }
        cJSON_DeleteItemFromObjectCaseSensitive(ingest, "mbsUserServiceAnmt");
        cJSON_AddItemToObject(ingest, "mbsUserServiceAnmt", cJSON_Duplicate(anmt, 1));
        text = print(ingest);
        cJSON_Delete(ingest);
    }
    cJSON_Delete(response);

    return text;
}

/*
 * The group message is one object, distributed once (the operating mode of the enumeration of TS 29.581, which TS 29.580 uses),
 * that the MBSTF pulls from the NEF (or that the NEF pushes to the MBSTF, when nef.group_msg_delivery.object_acquisition is push);
 * the NEF is a trusted AF, so the service area it gives is the internal one, and the start and
 * the end of the delivery are the active period of the ingest session.
 * Basis: 3GPP TS 29.581 V19.3.0, clause 6.1.6.3.4.
 */
char *nef_gm_build_ingest(const nef_group_msg_conf_t *conf, const char *us_id, const char *stored_text, const char *object_base,
        const char *object_id)
{
    cJSON *stored = cJSON_Parse(stored_text), *area = NULL, *doc = NULL, *infos = NULL, *info = NULL, *obj = NULL, *ids = NULL,
          *periods = NULL, *period = NULL;
    char *text = NULL;

    ogs_assert(stored);
    /*
     * The MBSF gets the service area as TAIs and cells, the translation of an external one; the area was checked when the request
     * came, and one that cannot be translated has no ingest session to be built for.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.7.2.
     */
    area = nef_area_internal(item(stored, "mbsServArea"));
    if (!area) {
        cJSON_Delete(stored);
        return NULL;
    }
    doc = cJSON_CreateObject();
    infos = cJSON_CreateObject();
    info = cJSON_CreateObject();
    obj = cJSON_CreateObject();
    ids = cJSON_CreateArray();
    periods = cJSON_CreateArray();
    period = cJSON_CreateObject();
    ogs_assert(doc && infos && info && obj && ids && periods && period);
    cJSON_AddStringToObject(doc, "mbsUserServId", us_id);

    cJSON_AddStringToObject(info, "maxContBitRate", conf->max_bit_rate);
    cJSON_AddStringToObject(info, "distrMethod", "OBJECT");
    /*
     * The NR RedCap UE information of the delivery is an attribute of the distribution session that the MBSF takes with the feature
     * 5MBS2, which the NEF names in the creation of the ingest session; the MBSF answers with the features it supports.
     * Basis: 3GPP TS 29.580 V19.6.0, clause 6.2.6.2.3.
     */
    if (cJSON_IsString(item(stored, "nrRedCapUeInfo")))
        cJSON_AddStringToObject(info, "nrRedCapUeInfo", item(stored, "nrRedCapUeInfo")->valuestring);
    cJSON_AddStringToObject(obj, "operatingMode", "SINGLE");
    /*
     * With the push of the object the object ingest base URI is the MBSF's to give, in its answer; with the pull it is the NEF's.
     * Basis: 3GPP TS 29.580 V19.6.0, clause 6.2.6.2.5.
     */
    cJSON_AddStringToObject(obj, "objAcqMethod", conf->push_objects ? "PUSH" : "PULL");
    cJSON_AddItemToArray(ids, cJSON_CreateString(object_id));
    cJSON_AddItemToObject(obj, "objAcqIds", ids);
    if (!conf->push_objects)
        cJSON_AddStringToObject(obj, "objIngUri", object_base);
    cJSON_AddItemToObject(info, "objDistrInfo", obj);
    cJSON_AddItemToObject(info, "tgtServAreas", area);
    cJSON_AddItemToObject(infos, DIST_KEY, info);
    cJSON_AddItemToObject(doc, "mbsDisSessInfos", infos);

    cJSON_AddStringToObject(period, "startTime", item(stored, "startTime")->valuestring);
    cJSON_AddStringToObject(period, "stopTime", item(stored, "endTime")->valuestring);
    cJSON_AddItemToArray(periods, period);
    cJSON_AddItemToObject(doc, "actPeriods", periods);
    cJSON_AddStringToObject(doc, "suppFeat", "1");

    text = print(doc);
    cJSON_Delete(doc);
    cJSON_Delete(stored);

    return text;
}

/* A service area replaces the one before it as a whole: what the new one does not have is removed */
static cJSON *area_replacing(cJSON *area)
{
    static const char *const members[] = { "ncgiList", "taiList", "intendedServAreaList", NULL };
    cJSON *copy = cJSON_Duplicate(area, 1);
    int i;

    ogs_assert(copy);
    for (i = 0; members[i]; i++) {
        if (!item(copy, members[i]))
            cJSON_AddNullToObject(copy, members[i]);
    }

    return copy;
}

char *nef_gm_build_ingest_patch(const nef_group_msg_conf_t *conf, cJSON *patch, const char *stored_text)
{
    cJSON *stored = cJSON_Parse(stored_text), *doc = cJSON_CreateObject(), *start = item(patch, "startTime"),
          *end = item(patch, "endTime"), *area = item(patch, "mbsServArea");
    char *text = NULL;

    ogs_assert(stored && doc);

    if (start || end) {
        cJSON *periods = cJSON_CreateArray(), *period = cJSON_CreateObject();

        ogs_assert(periods && period);
        cJSON_AddStringToObject(period, "startTime", (start ? start : item(stored, "startTime"))->valuestring);
        cJSON_AddStringToObject(period, "stopTime", (end ? end : item(stored, "endTime"))->valuestring);
        cJSON_AddItemToArray(periods, period);
        cJSON_AddItemToObject(doc, "actPeriods", periods);
    }
    if (area || cJSON_IsString(item(patch, "nrRedCapUeInfo"))) {
        cJSON *infos = cJSON_CreateObject(), *info = cJSON_CreateObject();

        ogs_assert(infos && info);
        if (area) {
            /*
             * An updated area in the form of geographical areas or civic addresses is translated before the MBSF gets it.
             * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.7.3.
             */
            cJSON *internal = nef_area_internal(area);

            if (internal) {
                cJSON_AddItemToObject(info, "tgtServAreas", area_replacing(internal));
                cJSON_Delete(internal);
            } else {
                ogs_error("The updated MBS service area of the delivery cannot be translated");
            }
        }
        /* the NR RedCap UE information of the distribution session changes with the delivery (feature 5MBS2 of TS 29.580) */
        if (cJSON_IsString(item(patch, "nrRedCapUeInfo")))
            cJSON_AddStringToObject(info, "nrRedCapUeInfo", item(patch, "nrRedCapUeInfo")->valuestring);
        if (cJSON_GetArraySize(info)) {
            /*
             * The entry is of the data type of the distribution session, whose two members are mandatory; the feature MBSPatchEnh,
             * whose type has none, is not negotiated, so they are stated again as they were provisioned.
             * Basis: 3GPP TS 29.580 V19.6.0, clause 6.2.6.2.4.
             */
            cJSON_AddStringToObject(info, "maxContBitRate", conf->max_bit_rate);
            cJSON_AddStringToObject(info, "distrMethod", "OBJECT");
            cJSON_AddItemToObject(infos, DIST_KEY, info);
            cJSON_AddItemToObject(doc, "mbsDisSessInfos", infos);
        } else {
            cJSON_Delete(info);
            cJSON_Delete(infos);
        }
    }

    if (cJSON_GetArraySize(doc))
        text = print(doc);
    cJSON_Delete(doc);
    cJSON_Delete(stored);

    return text;
}

/*
 * The NEF learns the delivery status from the events of the ingest session: the failures of a distribution session and the end of
 * the session.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.5.1.
 */
char *nef_gm_build_status_subsc(const char *ing_id, const char *dist_sess_id, const char *callback)
{
    cJSON *doc = cJSON_CreateObject(), *events = cJSON_CreateArray(), *event = NULL;
    char *text = NULL;
    int i;

    ogs_assert(doc && events);
    cJSON_AddStringToObject(doc, "mbsIngSessionId", ing_id);
    for (i = 0; failure_events[i]; i++) {
        event = cJSON_CreateObject();
        ogs_assert(event);
        cJSON_AddStringToObject(event, "statusEvent", failure_events[i]);
        if (dist_sess_id)
            cJSON_AddStringToObject(event, "mbsDistSessionId", dist_sess_id);
        cJSON_AddItemToArray(events, event);
    }
    event = cJSON_CreateObject();
    ogs_assert(event);
    cJSON_AddStringToObject(event, "statusEvent", "USER_DATA_ING_SESS_TERMINATED");
    cJSON_AddItemToArray(events, event);
    /* the NEF that waits for the announcement of a delivery that starts now is told when the MBSF has established it */
    event = cJSON_CreateObject();
    ogs_assert(event);
    cJSON_AddStringToObject(event, "statusEvent", "USER_DATA_ING_SESS_STARTED");
    cJSON_AddItemToArray(events, event);
    cJSON_AddItemToObject(doc, "eventSubscs", events);
    cJSON_AddStringToObject(doc, "notifUri", callback);
    text = print(doc);
    cJSON_Delete(doc);

    return text;
}

/* Whether the notification \p notif has the event \p name */
bool nef_gm_has_event(cJSON *notif, const char *name)
{
    cJSON *event = NULL;

    cJSON_ArrayForEach(event, item(notif, "eventNotifs")) {
        cJSON *event_name = item(event, "statusEvent");

        if (cJSON_IsString(event_name) && !strcmp(event_name->valuestring, name))
            return true;
    }

    return false;
}

int nef_gm_del_status(cJSON *notif)
{
    cJSON *events = item(notif, "eventNotifs"), *event = NULL;
    int status = -1;

    cJSON_ArrayForEach(event, events) {
        cJSON *name = item(event, "statusEvent");

        if (!cJSON_IsString(name))
            continue;
        if (in_list(failure_events, name->valuestring))
            return 0;
        if (in_list(end_events, name->valuestring))
            status = 1;
    }

    return status;
}

/*
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.5.2.6.
 */
char *nef_gm_af_notif(bool del_status)
{
    cJSON *doc = cJSON_CreateObject();
    char *text = NULL;

    ogs_assert(doc);
    cJSON_AddBoolToObject(doc, "delStatus", del_status);
    text = print(doc);
    cJSON_Delete(doc);

    return text;
}

char *nef_gm_object_base(const nef_group_msg_conf_t *conf)
{
    const char *host = conf->object_advertise;
    char *name = NULL, *base = NULL;

    if (!conf->object_address || conf->object_port <= 0)
        return NULL;
    if (!host) {
        const char *bracket = strchr(conf->object_address, ':') ? "[" : "", *close = *bracket ? "]" : "";

        name = ogs_msprintf("%s%s%s:%d", bracket, conf->object_address, close, conf->object_port);
        host = name;
    }
    base = ogs_msprintf("http://%s/%s/%s/", host, NEF_OBJECT_API_NAME, OGS_SBI_API_V1);
    if (name)
        ogs_free(name);

    return base;
}

/*
 * The URL at the MBSTF that the NEF pushes the object to: the object ingest base URI that the MBSF gave in its answer to the creation
 * of the ingest session, and the path of the object relative to it (objAcqIds); NULL when the MBSF gave no base URI.
 * Basis: 3GPP TS 29.580 V19.6.0, clause 6.2.6.2.5.
 */
char *nef_gm_push_uri(const char *ingest_text, const char *object_id)
{
    cJSON *ingest = ingest_text ? cJSON_Parse(ingest_text) : NULL;
    cJSON *base = item(item(item(item(ingest, "mbsDisSessInfos"), DIST_KEY), "objDistrInfo"), "objIngUri");
    char *uri = NULL;

    if (cJSON_IsString(base) && base->valuestring[0] && object_id) {
        size_t len = strlen(base->valuestring);

        uri = ogs_msprintf("%s%s%s", base->valuestring, base->valuestring[len - 1] == '/' ? "" : "/", object_id);
    }
    cJSON_Delete(ingest);

    return uri;
}

/*
 * The request that pushes the object of the group message delivery, the decoded payload, to the MBSTF (HTTP PUT of the object at
 * \p uri), and the one that cancels it (HTTP DELETE). NULL when the payload is not base64.
 * Basis: 3GPP TS 26.502 V19.6.0, clause B.2.2 (the MBS Application Provider pushes objects into the MBSTF using HTTP PUT).
 */
ogs_sbi_request_t *nef_gm_build_push(const char *uri, const char *payload_base64)
{
    ogs_sbi_request_t *request = NULL;
    uint8_t *data = NULL;
    int size;

    ogs_assert(uri);
    ogs_assert(payload_base64);

    size = ogs_base64_decoded_size(payload_base64);
    if (size < 0)
        return NULL;
    data = ogs_malloc(size + 1);
    ogs_assert(data);
    size = size ? ogs_base64_decode_to_buffer(data, size, payload_base64) : 0;
    if (size < 0) {
        ogs_free(data);
        return NULL;
    }
    data[size] = 0;

    request = ogs_sbi_request_new();
    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_PUT);
    request->h.uri = ogs_strdup(uri);
    ogs_assert(request->h.method && request->h.uri);
    request->http.content = (char *)data;
    request->http.content_length = size;
    ogs_sbi_header_set(request->http.headers, OGS_SBI_CONTENT_TYPE, "application/octet-stream");

    return request;
}

ogs_sbi_request_t *nef_gm_build_push_cancel(const char *uri)
{
    ogs_sbi_request_t *request = ogs_sbi_request_new();

    ogs_assert(uri);
    ogs_assert(request);
    request->h.method = ogs_strdup(OGS_SBI_HTTP_METHOD_DELETE);
    request->h.uri = ogs_strdup(uri);
    ogs_assert(request->h.method && request->h.uri);

    return request;
}

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, int status, const char *title,
        const char *detail, const char *cause)
{
    ogs_error("%s [%d]: %s", title, status, detail ? detail : "");
    ogs_assert(true == nef_relay_send_error(stream, status, message, title, detail, cause));
}

/* {apiRoot}/3gpp-mbs-group-msg/v1/deliveries/{delRef} */
static char *nef_uri_of(ogs_sbi_stream_t *stream, const char *res_id)
{
    ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
    ogs_sbi_header_t h;

    ogs_assert(server);

    memset(&h, 0, sizeof(h));
    h.service.name = (char *)NEF_API_NAME_MBS_GROUP_MSG;
    h.api.version = (char *)OGS_SBI_API_V1;
    h.resource.component[0] = (char *)NEF_RESOURCE_NAME_DELIVERIES;
    h.resource.component[1] = (char *)res_id;

    return ogs_sbi_server_uri(server, &h);
}

/* Send \p method to the service of the MBSF for \p res; the resource is that at \p res_uri, or the collection when that is NULL */
static int to_mbsf(nef_res_t *res, ogs_sbi_stream_t *stream, bool ingest, const char *resource, const char *res_uri,
        const char *method, const char *content_type, const char *body)
{
    char *id = res_uri ? nef_uri_last_segment(res_uri) : NULL;
    nef_relay_t relay;
    int rv;

    memset(&relay, 0, sizeof(relay));
    relay.method = method;
    relay.service_name = ingest ? ING_SERVICE : US_SERVICE;
    relay.resource = resource;
    relay.res_id = id;
    relay.content_type = content_type;
    relay.body = body;

    rv = nef_sbi_discover_and_send(ingest ? OpenAPI_service_name_nmbsf_mbs_ud_ingest : OpenAPI_service_name_nmbsf_mbs_us, NULL,
            nef_relay_build_request, res, stream, &relay);
    if (id)
        ogs_free(id);

    return rv;
}

static void set_string(char **dst, const char *value);

/* The exchange with the MBSTF is no SBI service: its answer comes to this callback with the delivery and the AF request it is for */
typedef struct {
    ogs_pool_id_t res_id;
    ogs_pool_id_t stream_id;
} mbstf_ctx_t;

static int mbstf_cb(int status, ogs_sbi_response_t *response, void *data)
{
    mbstf_ctx_t *ctx = data;
    nef_res_t *res = nef_res_find_by_id(ctx->res_id);
    ogs_sbi_stream_t *stream = ctx->stream_id >= OGS_MIN_POOL_ID && ctx->stream_id <= OGS_MAX_POOL_ID ?
        ogs_sbi_stream_find_by_id(ctx->stream_id) : NULL;
    int code = status == OGS_OK && response ? response->status : 0;

    ogs_free(ctx);
    nef_groupmsg_mbstf_result(res, stream, code);
    if (response)
        ogs_sbi_response_free(response);

    return OGS_OK;
}

/* The request to the MBSTF leaves; false when it cannot be sent (the exchange does not take place) */
static bool to_mbstf(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_request_t *request)
{
    ogs_sbi_client_t *client = NULL;
    mbstf_ctx_t *ctx = NULL;
    bool rc = false;

    if (!request)
        return false;
    client = ogs_sbi_client_find_or_add_by_uri(request->h.uri);
    if (!client) {
        ogs_error("No client for the MBSTF [%s]", request->h.uri);
        ogs_sbi_request_free(request);
        return false;
    }
    ctx = ogs_calloc(1, sizeof(*ctx));
    ogs_assert(ctx);
    ctx->res_id = res->id;
    ctx->stream_id = stream ? ogs_sbi_id_from_stream(stream) : OGS_INVALID_POOL_ID;
    rc = ogs_sbi_send_request_to_client(client, mbstf_cb, request, ctx);
    ogs_sbi_request_free(request);
    if (!rc)
        ogs_free(ctx);

    return rc;
}

/* What the NEF created at the MBSF for a delivery that did not come about goes, the ingest session first; nobody waits for it */
static void rollback(nef_res_t *res)
{
    /* an object that was pushed is cancelled at the MBSTF as well (an answer to that changes nothing) */
    if (res->push_uri) {
        (void)to_mbstf(res, NULL, nef_gm_build_push_cancel(res->push_uri));
        set_string(&res->push_uri, NULL);
    }
    if (res->producer_uri) {
        res->phase = GM_ROLLBACK_ING;
        if (to_mbsf(res, NULL, true, ING_RESOURCE, res->producer_uri, OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL) == OGS_OK)
            return;
    } else if (res->us_uri) {
        res->phase = GM_ROLLBACK_US;
        if (to_mbsf(res, NULL, false, US_RESOURCE, res->us_uri, OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL) == OGS_OK)
            return;
    }
    nef_res_remove(res);
}

/*
 * The ingest session goes first and then the MBS User Service it belongs to.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.7.4.
 */
static void delete_ingest(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    res->phase = GM_DELETE_ING;
    if (to_mbsf(res, stream, true, ING_RESOURCE, res->producer_uri, OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL) != OGS_OK)
        res->phase = GM_NONE;
}

static void create_subscription(nef_res_t *res, ogs_sbi_stream_t *stream);

/*
 * The MBSF nominated the object ingest base URI of the MBSTF in the answer to the creation of the ingest session: the NEF, the MBS
 * Application Provider, pushes the object there. The AF is answered 502 when the MBSF gave no base URI or the object cannot be sent.
 * Basis: 3GPP TS 29.580 V19.6.0, clause 6.2.6.2.5.
 */
static void push_object(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    char *uri = nef_gm_push_uri(res->ing_text, res->res_id);
    cJSON *stored = res->body ? cJSON_Parse(res->body) : NULL, *payload = item(stored, "payload");

    if (!uri) {
        send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the MBSF", "objIngUri", NULL);
        cJSON_Delete(stored);
        rollback(res);
        return;
    }
    set_string(&res->push_uri, uri);
    res->phase = GM_PUSH;
    if (!cJSON_IsString(payload) || !to_mbstf(res, stream, nef_gm_build_push(uri, payload->valuestring))) {
        send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "The object cannot be pushed to the MBSTF", uri, NULL);
        set_string(&res->push_uri, NULL);
        ogs_free(uri);
        cJSON_Delete(stored);
        rollback(res);
        return;
    }
    ogs_free(uri);
    cJSON_Delete(stored);
}

/* The answer of the MBSTF to what the NEF sent it (\p code is 0 when there was none); \p res is NULL when the delivery has gone */
void nef_groupmsg_mbstf_result(nef_res_t *res, ogs_sbi_stream_t *stream, int code)
{
    bool ok = code >= 200 && code < 300;

    if (!res)
        return;

    if (res->phase == GM_PUSH) {
        if (!stream) {
            ogs_error("The AF request of the group message delivery [%s] has already gone", res->res_id);
            rollback(res);
        } else if (!ok) {
            send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "The MBSTF did not take the object", res->push_uri, NULL);
            set_string(&res->push_uri, NULL);
            rollback(res);
        } else {
            create_subscription(res, stream);
        }
        return;
    }

    if (res->phase == GM_DELETE_PUSH) {
        /* the cancellation is optional ("may"): whatever the MBSTF answers, the ingest session is deleted next */
        if (!ok)
            ogs_warn("The MBSTF did not cancel the object of the delivery [%s]: status [%d]", res->res_id, code);
        set_string(&res->push_uri, NULL);
        if (stream)
            delete_ingest(res, stream);
        else
            res->phase = GM_NONE;
        return;
    }

    /* the new object of a modification, or the cancellation of an object of a delivery that did not come about */
    if (!ok)
        ogs_warn("The MBSTF did not do what the NEF asked for the delivery [%s]: status [%d]", res->res_id, code);
}

static bool ready(nef_res_t *res)
{
    return res && res->subsc_uri && res->phase != GM_CREATE_WAIT && res->phase != GM_CREATE_ANN && res->phase < GM_ROLLBACK_ING;
}

/* Whether the representation \p stored_text has the attribute \p name, a string */
static bool stored_has_string(const char *stored_text, const char *name)
{
    cJSON *stored = stored_text ? cJSON_Parse(stored_text) : NULL;
    bool has = cJSON_IsString(item(stored, name));

    cJSON_Delete(stored);

    return has;
}

static void set_string(char **dst, const char *value)
{
    if (*dst)
        ogs_free(*dst);
    *dst = value ? ogs_strdup(value) : NULL;
}

static void send_representation(ogs_sbi_stream_t *stream, int status, nef_res_t *res, const char *location, const char *unserved)
{
    char *text = nef_gm_af_representation_with(res->body, res->ing_text, unserved);

    nef_relay_send(stream, status, NULL, location, text);
    cJSON_free(text);
}

static void create_ingest(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    char *us_id = nef_uri_last_segment(res->us_uri), *base = NULL, *body = NULL;

    /* the object server is the NEF's own, for an MBSTF that pulls: the NEF that pushes has none */
    if (!nef_self()->group_msg.push_objects)
        base = nef_gm_object_base(&nef_self()->group_msg);
    ogs_assert(us_id && (base || nef_self()->group_msg.push_objects));
    body = nef_gm_build_ingest(&nef_self()->group_msg, us_id, res->body, base, res->res_id);
    ogs_free(us_id);
    if (base)
        ogs_free(base);

    res->phase = GM_CREATE_ING;
    if (to_mbsf(res, stream, true, ING_RESOURCE, NULL, OGS_SBI_HTTP_METHOD_POST, OGS_SBI_CONTENT_JSON_TYPE, body) != OGS_OK)
        rollback(res);
    cJSON_free(body);
}

static void create_subscription(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    char *ing_id = nef_uri_last_segment(res->producer_uri), *callback = NULL, *body = NULL;
    cJSON *ing = res->ing_text ? cJSON_Parse(res->ing_text) : NULL, *info = NULL, *dist = NULL;

    info = item(item(ing, "mbsDisSessInfos"), DIST_KEY);
    dist = item(info, "mbsDistSessionId");
    callback = nef_callback_uri_of(ogs_sbi_server_from_stream(stream), NEF_CALLBACK_RESOURCE_GROUP_STATUS, res->res_id);
    ogs_assert(ing_id && callback);
    body = nef_gm_build_status_subsc(ing_id, cJSON_IsString(dist) ? dist->valuestring : NULL, callback);
    ogs_free(ing_id);
    ogs_free(callback);
    cJSON_Delete(ing);

    res->phase = GM_CREATE_SUB;
    if (to_mbsf(res, stream, true, SUBSC_RESOURCE, NULL, OGS_SBI_HTTP_METHOD_POST, OGS_SBI_CONTENT_JSON_TYPE, body) != OGS_OK)
        rollback(res);
    cJSON_free(body);
}

/*
 * The NEF triggers the provisioning of the MBSF: the MBS User Service first, then the ingest session of the object.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.7.2.
 */
static void handle_create(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = request->http.content ? cJSON_Parse(request->http.content) : NULL, *af_id = NULL;
    nef_res_t *res = NULL;
    char *stored = NULL, *body = NULL;
    int status = nef_gm_check_create(doc, &detail, &cause);

    if (status) {
        send_error(stream, message, status, status == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED ? "Not implemented" : "Invalid request",
                detail, cause);
        cJSON_Delete(doc);
        return;
    }
    if (!nef_group_msg_configured()) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, "Not implemented",
                "nef.group_msg_delivery is not configured", NULL);
        cJSON_Delete(doc);
        return;
    }
    af_id = item(doc, "afId");
    if (!nef_af_is_authorized(af_id ? af_id->valuestring : NULL)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not authorized", NULL, NULL);
        cJSON_Delete(doc);
        return;
    }
    if ((status = nef_gm_check_area(doc, &detail, &cause)) != 0) {
        send_error(stream, message, status, "MBS service area not supported", detail, cause);
        cJSON_Delete(doc);
        return;
    }

    stored = nef_gm_stored(doc);
    res = nef_res_add(NEF_RES_GROUP_MSG, NULL, stored);
    cJSON_free(stored);
    if (!res) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "No resource", NULL, NULL);
        cJSON_Delete(doc);
        return;
    }
    set_string(&res->af_id, af_id ? af_id->valuestring : NULL);
    set_string(&res->af_notif_uri, item(doc, "notifUri")->valuestring);

    body = nef_gm_build_user_service(&nef_self()->group_msg, item(doc, "extGroupId")->valuestring);
    cJSON_Delete(doc);

    res->phase = GM_CREATE_US;
    if (to_mbsf(res, stream, false, US_RESOURCE, NULL, OGS_SBI_HTTP_METHOD_POST, OGS_SBI_CONTENT_JSON_TYPE, body) != OGS_OK)
        nef_res_remove(res);
    cJSON_free(body);
}

/* The changes of the AF are applied to the representation of the delivery, and the AF is answered with it */
static void apply_update(nef_res_t *res, ogs_sbi_stream_t *stream, const char *mbsf_answer)
{
    cJSON *patch = cJSON_Parse(res->pending_body), *uri = item(patch, "notifUri");
    char *text = NULL, *unserved = mbsf_answer ? nef_gm_area_without_mbs(res->pending_body, mbsf_answer) : NULL;

    ogs_assert(patch);
    if (cJSON_IsString(uri))
        set_string(&res->af_notif_uri, uri->valuestring);
    text = nef_gm_stored_patched(res->body, patch);
    nef_res_set_body(res, text);
    cJSON_free(text);
    /* an object that the NEF pushed is replaced by the new payload at the same URL; the answer to the AF does not wait for it */
    if (res->push_uri && cJSON_IsString(item(patch, "payload")))
        (void)to_mbstf(res, NULL, nef_gm_build_push(res->push_uri, item(patch, "payload")->valuestring));
    cJSON_Delete(patch);
    set_string(&res->pending_body, NULL);
    res->phase = GM_NONE;
    send_representation(stream, OGS_SBI_HTTP_STATUS_OK, res, NULL, unserved);
    if (unserved)
        cJSON_free(unserved);
}

static void handle_update(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *patch = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    int status = nef_gm_check_patch(patch, &detail, &cause);
    char *body = NULL;

    if (status) {
        send_error(stream, message, status, status == OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED ? "Not implemented" : "Invalid request",
                detail, cause);
        cJSON_Delete(patch);
        return;
    }

    if ((status = nef_gm_check_area(patch, &detail, &cause)) != 0) {
        send_error(stream, message, status, "MBS service area not supported", detail, cause);
        cJSON_Delete(patch);
        return;
    }

    /* the NR RedCap UE information goes to the MBSF only if it supports the feature 5MBS2 (TS 29.500 V19.7.1 clause 6.6.2) */
    if (cJSON_IsString(item(patch, "nrRedCapUeInfo")) && !(nef_gm_mbsf_features(res->ing_text) & NEF_GM_FEAT_5MBS2)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, "Not implemented", "nrRedCapUeInfo", NULL);
        cJSON_Delete(patch);
        return;
    }

    /* the AF patch is applied to the representation once the MBSF has made the changes it has to make */
    set_string(&res->pending_body, request->http.content);
    body = nef_gm_build_ingest_patch(&nef_self()->group_msg, patch, res->body);
    cJSON_Delete(patch);
    if (body) {
        res->phase = GM_UPDATE_ING;
        if (to_mbsf(res, stream, true, ING_RESOURCE, res->producer_uri, OGS_SBI_HTTP_METHOD_PATCH, OGS_SBI_CONTENT_MERGE_PATCH_TYPE,
                    body) != OGS_OK) {
            res->phase = GM_NONE;
            set_string(&res->pending_body, NULL);
        }
        cJSON_free(body);
        return;
    }

    apply_update(res, stream, NULL);
}

static void collection_get(ogs_sbi_stream_t *stream)
{
    cJSON *array = cJSON_CreateArray();
    nef_res_t *res = NULL;
    char *text = NULL;

    ogs_assert(array);
    ogs_list_for_each(&nef_self()->res_list[NEF_RES_GROUP_MSG], res) {
        if (ready(res) && nef_af_is_authorized(res->af_id)) {
            char *rep = nef_gm_af_representation(res->body, res->ing_text);

            cJSON_AddItemToArray(array, cJSON_Parse(rep));
            cJSON_free(rep);
        }
    }
    text = print(array);
    nef_relay_send(stream, OGS_SBI_HTTP_STATUS_OK, NULL, NULL, text);
    cJSON_free(text);
    cJSON_Delete(array);
}

void nef_groupmsg_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *method = message->h.method, *seg1 = message->h.resource.component[1];
    nef_gm_route_e route = nef_gm_route(message->h.resource.component[0], seg1, message->h.resource.component[2]);
    nef_res_t *res = NULL;

    ogs_assert(stream);

    switch (route) {
    case NEF_GM_ROUTE_DELIVERIES:
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST))
            handle_create(stream, message, request);
        else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET))
            collection_get(stream);
        else
            nef_relay_send_method_not_allowed(stream, message, "GET, POST");
        break;

    case NEF_GM_ROUTE_DELIVERY:
        res = nef_res_find(NEF_RES_GROUP_MSG, seg1);
        if (strcmp(method, OGS_SBI_HTTP_METHOD_GET) && strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) &&
            strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
            nef_relay_send_method_not_allowed(stream, message, "GET, PATCH, DELETE");
        } else if (!ready(res)) {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not found", message->h.uri, NULL);
        } else if (!nef_af_is_authorized(res->af_id)) {
            send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not authorized", NULL, NULL);
        } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
            send_representation(stream, OGS_SBI_HTTP_STATUS_OK, res, NULL, NULL);
        } else if (res->phase != GM_NONE) {
            /* one operation at a time on a delivery */
            send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "An operation on the delivery is in progress", NULL,
                    NULL);
        } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
            handle_update(res, stream, message, request);
        } else {
            /*
             * An object that the NEF pushed to the MBSTF is cancelled there first.
             * Basis: 3GPP TS 23.247 V19.3.0, clause 7.5.3.
             */
            if (res->push_uri) {
                res->phase = GM_DELETE_PUSH;
                if (to_mbstf(res, stream, nef_gm_build_push_cancel(res->push_uri)))
                    break;
                /* the cancellation is optional: when it cannot be sent the ingest session goes on */
                set_string(&res->push_uri, NULL);
            }
            delete_ingest(res, stream);
        }
        break;

    default:
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Invalid resource name", message->h.resource.component[0],
                "RESOURCE_URI_STRUCTURE_NOT_FOUND");
        break;
    }
}

/* The MBSF failed a step of the creation: the AF is told what the MBSF said, and what was created is taken down */
static void fail_creation(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response, const char *what)
{
    if (stream) {
        if (response->status >= 300)
            nef_relay_producer_error(stream, response);
        else
            send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the MBSF", what, NULL);
    }
    rollback(res);
}

/* True once the URI of what the MBSF created is in \p uri; else the creation has failed and \p res may be gone */
static bool created(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response, char **uri, const char *what)
{
    const char *location = ogs_sbi_header_get(response->http.headers, OGS_SBI_LOCATION);

    if (response->status != OGS_SBI_HTTP_STATUS_CREATED || !location) {
        ogs_error("The %s was not created as TS 29.580 says: status [%d]", what, response->status);
        fail_creation(res, stream, response, what);
        return false;
    }
    set_string(uri, location);

    return true;
}

/* The delivery is provisioned at the MBSF: the AF is answered with its representation */
static void finish_creation(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    char *location = nef_uri_of(stream, res->res_id), *unserved = nef_gm_area_without_mbs(res->body, res->ing_text);

    res->phase = GM_NONE;
    send_representation(stream, OGS_SBI_HTTP_STATUS_CREATED, res, location, unserved);
    ogs_free(location);
    if (unserved)
        cJSON_free(unserved);
}

static void announcement_wait_cb(void *data)
{
    ogs_event_t *e = ogs_event_new(NEF_EVT_GM_ANN_WAIT);

    ogs_assert(e);
    e->sbi.data = data;
    if (ogs_queue_push(ogs_app()->queue, e) != OGS_OK) {
        ogs_error("ogs_queue_push() failed in the announcement wait timer");
        ogs_event_free(e);
    }
}

/*
 * The AF waits for the answer to its creation until the MBSF has established the delivery (it notifies USER_DATA_ING_SESS_STARTED) or
 * the wait nef.group_msg_delivery.announcement_wait_ms is over. The specifications give no time for it.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.5.2.3.
 */
static void wait_for_established(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    if (!res->timer) {
        res->timer = ogs_timer_add(ogs_app()->timer_mgr, announcement_wait_cb, OGS_UINT_TO_POINTER(res->id));
        ogs_assert(res->timer);
    }
    res->wait_stream_id = ogs_sbi_id_from_stream(stream);
    res->phase = GM_CREATE_WAIT;
    ogs_timer_start(res->timer, ogs_time_from_msec(nef_self()->group_msg.ann_wait_ms));
}

/* The wait ends: the request of the AF, or NULL when the AF has gone */
static ogs_sbi_stream_t *end_wait(nef_res_t *res)
{
    ogs_sbi_stream_t *stream = NULL;

    if (res->timer)
        ogs_timer_stop(res->timer);
    if (res->wait_stream_id >= OGS_MIN_POOL_ID && res->wait_stream_id <= OGS_MAX_POOL_ID)
        stream = ogs_sbi_stream_find_by_id(res->wait_stream_id);
    res->wait_stream_id = OGS_INVALID_POOL_ID;

    return stream;
}

/* The MBSF has established the delivery: it is asked for the announcement, and the AF has its answer with what it gives */
static void announce_after_wait(nef_res_t *res)
{
    ogs_sbi_stream_t *stream = end_wait(res);
    char *body = NULL;

    if (!stream) {
        ogs_error("The AF request of the group message delivery [%s] has already gone", res->res_id);
        rollback(res);
        return;
    }
    body = nef_gm_build_announcement_request(res->body);
    res->phase = GM_CREATE_ANN;
    if (to_mbsf(res, stream, true, ING_RESOURCE, res->producer_uri, OGS_SBI_HTTP_METHOD_PATCH, OGS_SBI_CONTENT_MERGE_PATCH_TYPE,
                body) != OGS_OK)
        finish_creation(res, stream);
    cJSON_free(body);
}

/* The wait for the MBSF to establish the delivery is over: the AF has its answer without the announcement the MBSF has not given */
void nef_groupmsg_announcement_wait_over(nef_res_t *res)
{
    ogs_sbi_stream_t *stream = NULL;

    if (res->phase != GM_CREATE_WAIT)
        return;
    stream = end_wait(res);
    if (!stream) {
        ogs_error("The AF request of the group message delivery [%s] has already gone", res->res_id);
        rollback(res);
        return;
    }
    ogs_warn("The MBSF has not established the group message delivery [%s] in %d ms: the AF is answered without the announcement",
            res->res_id, nef_self()->group_msg.ann_wait_ms);
    finish_creation(res, stream);
}

void nef_groupmsg_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    bool ok = response->status >= 200 && response->status < 300;
    const char *content = response->http.content_length ? response->http.content : NULL;
    unsigned phase = res->phase;

    ogs_assert(res);

    /* the AF has gone: what was created at the MBSF is taken down, and an update or a deletion is left as it was */
    if (!stream && phase >= GM_CREATE_US && phase <= GM_DELETE_US) {
        const char *loc = ogs_sbi_header_get(response->http.headers, OGS_SBI_LOCATION);

        ogs_error("The AF request of the group message delivery [%s] has already gone", res->res_id);
        if (phase == GM_CREATE_US && ok && loc)
            set_string(&res->us_uri, loc);
        else if (phase == GM_CREATE_ING && ok && loc)
            set_string(&res->producer_uri, loc);
        if (phase <= GM_CREATE_ANN) {
            rollback(res);
        } else {
            res->phase = GM_NONE;
            set_string(&res->pending_body, NULL);
        }
        return;
    }

    switch (phase) {
    case GM_CREATE_US:
        if (created(res, stream, response, &res->us_uri, "MBS User Service"))
            create_ingest(res, stream);
        break;

    case GM_CREATE_ING:
        if (!created(res, stream, response, &res->producer_uri, "MBS User Data Ingest Session"))
            break;
        set_string(&res->ing_text, content);
        /*
         * An MBSF that does not support the feature 5MBS2 ignores the NR RedCap UE information, which the delivery then cannot have:
         * the AF is refused, not left to think that it is applied.
         * Basis: 3GPP TS 29.500 V19.7.1, clause 6.6.2.
         */
        if (stored_has_string(res->body, "nrRedCapUeInfo") && !(nef_gm_mbsf_features(res->ing_text) & NEF_GM_FEAT_5MBS2)) {
            send_error(stream, NULL, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, "Not implemented", "nrRedCapUeInfo", NULL);
            rollback(res);
            break;
        }
        if (nef_self()->group_msg.push_objects)
            push_object(res, stream);
        else
            create_subscription(res, stream);
        break;

    case GM_CREATE_SUB:
        if (!created(res, stream, response, &res->subsc_uri, "status subscription"))
            break;
        /*
         * The creation response carries the announcement of the MBS User Service: the MBSF does not return it to the creation of
         * the ingest session, so the NEF asks for it with a modification that changes nothing, when it can be had.
         * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.5.2.3.
         */
        if (nef_gm_announcement_due(&nef_self()->group_msg, res->ing_text)) {
            char *body = nef_gm_build_announcement_request(res->body);

            res->phase = GM_CREATE_ANN;
            if (to_mbsf(res, stream, true, ING_RESOURCE, res->producer_uri, OGS_SBI_HTTP_METHOD_PATCH, OGS_SBI_CONTENT_MERGE_PATCH_TYPE,
                        body) == OGS_OK) {
                cJSON_free(body);
                break;
            }
            cJSON_free(body);
        } else if (nef_gm_announcement_awaited(&nef_self()->group_msg, res->ing_text, res->body, ogs_time_now())) {
            wait_for_established(res, stream);
            break;
        }
        finish_creation(res, stream);
        break;

    case GM_CREATE_ANN:
        /* a delivery without the announcement is still created: the MBSF has none to give yet */
        if (ok) {
            char *merged = nef_gm_with_announcement(res->ing_text, content);

            if (merged) {
                set_string(&res->ing_text, merged);
                cJSON_free(merged);
            }
        } else {
            ogs_warn("The MBSF has no announcement for the delivery [%s]: status [%d]", res->res_id, response->status);
        }
        finish_creation(res, stream);
        break;

    case GM_UPDATE_ING:
        if (!ok) {
            res->phase = GM_NONE;
            set_string(&res->pending_body, NULL);
            nef_relay_producer_error(stream, response);
            break;
        }
        /* the announcement the MBSF returned may be in the answer to the AF, and the area it reduced */
        {
            char *merged = nef_gm_with_announcement(res->ing_text, content);

            if (merged) {
                set_string(&res->ing_text, merged);
                cJSON_free(merged);
            }
        }
        apply_update(res, stream, content);
        break;

    case GM_DELETE_ING:
        /* an ingest session the MBSF no longer has leaves only the MBS User Service to delete */
        if (!ok && response->status != OGS_SBI_HTTP_STATUS_NOT_FOUND) {
            res->phase = GM_NONE;
            nef_relay_producer_error(stream, response);
            break;
        }
        set_string(&res->producer_uri, NULL);
        res->phase = GM_DELETE_US;
        if (to_mbsf(res, stream, false, US_RESOURCE, res->us_uri, OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL) != OGS_OK)
            res->phase = GM_NONE;
        break;

    case GM_DELETE_US:
        if (!ok && response->status != OGS_SBI_HTTP_STATUS_NOT_FOUND) {
            res->phase = GM_NONE;
            nef_relay_producer_error(stream, response);
            break;
        }
        nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
        nef_res_remove(res);
        break;

    case GM_ROLLBACK_ING:
        if (!ok)
            ogs_warn("The ingest session of the delivery that failed could not be deleted: status [%d]", response->status);
        set_string(&res->producer_uri, NULL);
        if (res->us_uri) {
            res->phase = GM_ROLLBACK_US;
            if (to_mbsf(res, NULL, false, US_RESOURCE, res->us_uri, OGS_SBI_HTTP_METHOD_DELETE, NULL, NULL) == OGS_OK)
                break;
        }
        nef_res_remove(res);
        break;

    case GM_ROLLBACK_US:
        if (!ok)
            ogs_warn("The MBS User Service of the delivery that failed could not be deleted: status [%d]", response->status);
        nef_res_remove(res);
        break;

    default:
        ogs_error("Unexpected answer of the MBSF in step [%u] of a group message delivery", phase);
        break;
    }
}

/*
 * The status of the delivery reaches the AF once, as the MBSF reports the end of the ingest session or a failure.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.7.5.
 */
void nef_groupmsg_handle_notification(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *id = message->h.resource.component[1];
    nef_res_t *res = NULL;
    cJSON *doc = NULL;
    char *text = NULL;
    bool waiting, established;
    int status;

    ogs_assert(stream);

    if (!message->h.resource.component[0] || strcmp(message->h.resource.component[0], NEF_CALLBACK_RESOURCE_GROUP_STATUS) || !id) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Invalid resource name", message->h.resource.component[0],
                "RESOURCE_URI_STRUCTURE_NOT_FOUND");
        return;
    }
    if (strcmp(message->h.method, OGS_SBI_HTTP_METHOD_POST)) {
        nef_relay_send_method_not_allowed(stream, message, "POST");
        return;
    }
    res = nef_res_find(NEF_RES_GROUP_MSG, id);
    waiting = res && res->phase == GM_CREATE_WAIT;
    if (!waiting && (!ready(res) || !res->af_notif_uri)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Unknown delivery", id, NULL);
        return;
    }

    doc = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    if (!cJSON_IsObject(doc) || !cJSON_IsArray(item(doc, "eventNotifs"))) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The notification has no eventNotifs", "eventNotifs",
                "MANDATORY_IE_MISSING");
        cJSON_Delete(doc);
        return;
    }

    status = nef_gm_del_status(doc);
    established = nef_gm_has_event(doc, "USER_DATA_ING_SESS_STARTED");
    cJSON_Delete(doc);
    nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);

    if (waiting) {
        ogs_sbi_stream_t *af_stream = NULL;

        /* the MBSF has established the delivery: the announcement is asked for; an event that says nothing of that leaves the wait as it was */
        if (status != 0) {
            if (established)
                announce_after_wait(res);
            return;
        }
        /* the MBSF failed it: the AF has its answer, and is told the status next */
        af_stream = end_wait(res);
        if (!af_stream) {
            ogs_error("The AF request of the group message delivery [%s] has already gone", res->res_id);
            rollback(res);
            return;
        }
        finish_creation(res, af_stream);
    }

    if (status < 0 || status == res->del_status)
        return;
    res->del_status = status;
    text = nef_gm_af_notif(status == 1);
    if (nef_relay_notify_af(res->af_notif_uri, text))
        ogs_info("Status of the group message delivery [%s] passed on to the AF at [%s]: delStatus [%s]", id, res->af_notif_uri,
                status == 1 ? "true" : "false");
    else
        ogs_error("The status of the group message delivery [%s] could not be sent to the AF", id);
    cJSON_free(text);
}

/*
 * The MBSTF pulls the file the NEF made of the payload; the server gives nothing else.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.5.1.
 */
void nef_groupmsg_handle_object_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    nef_res_t *res = NULL;
    cJSON *stored = NULL, *payload = NULL;
    ogs_sbi_response_t *response = NULL;
    uint8_t *data = NULL;
    int size;

    (void)request;
    ogs_assert(stream);

    if (strcmp(message->h.method, OGS_SBI_HTTP_METHOD_GET)) {
        nef_relay_send_method_not_allowed(stream, message, "GET");
        return;
    }
    res = nef_res_find(NEF_RES_GROUP_MSG, message->h.resource.component[0]);
    stored = res && res->body ? cJSON_Parse(res->body) : NULL;
    payload = item(stored, "payload");
    if (!cJSON_IsString(payload)) {
        cJSON_Delete(stored);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not found", message->h.uri, NULL);
        return;
    }

    size = ogs_base64_decoded_size(payload->valuestring);
    ogs_assert(size >= 0);
    data = ogs_malloc(size + 1);
    ogs_assert(data);
    size = size ? ogs_base64_decode_to_buffer(data, size, payload->valuestring) : 0;
    cJSON_Delete(stored);
    if (size < 0) {
        ogs_free(data);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "The payload cannot be decoded", NULL, NULL);
        return;
    }

    response = ogs_sbi_response_new();
    ogs_assert(response);
    response->status = OGS_SBI_HTTP_STATUS_OK;
    response->http.content = (char *)data;
    response->http.content_length = size;
    ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, "application/octet-stream");
    ogs_info("Object of the group message delivery [%s] pulled [%d bytes]", res->res_id, size);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}
