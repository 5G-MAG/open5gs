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

#include "nnef-pp.h"
#include "nnef-relay-api.h"
#include "nnef-session.h"
#include "sbi-path.h"

#define GROUP_RESOURCE "mbs-group-membership"
#define PP_DATA_RESOURCE "pp-data"
#define AF_INSTANCE_ID "af-instance-id"
#define EXT_GROUP_ID_PREFIX "extgroupid-"

/* The attributes of MbsPpData the NEF serves, and those of the PpData of the UDM they become */
#define AUTH_DATA "mbsSessAuthData"
#define ASSIST_INFO "mbsSessAssistInfo"
#define PP_AUTH "5mbsAuthorizationInfo"
#define PP_ASSIST "mbsAssistanceInfo"

static char detail_buffer[128];

static int bad_request(const char *name, const char **detail, const char **cause, const char *why)
{
    snprintf(detail_buffer, sizeof(detail_buffer), "%s", name);
    *detail = detail_buffer;
    *cause = why;

    return OGS_SBI_HTTP_STATUS_BAD_REQUEST;
}

static cJSON *member(const cJSON *doc, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(doc, name);
}

static const char *string_of(const cJSON *doc, const char *name)
{
    cJSON *item = member(doc, name);

    return cJSON_IsString(item) ? item->valuestring : NULL;
}

/* A copy of \p text for ogs_free(), from a string that cJSON allocated */
static char *print_json(const cJSON *doc)
{
    char *text = cJSON_PrintUnformatted(doc), *copy = NULL;

    ogs_assert(text);
    copy = ogs_strdup(text);
    ogs_assert(copy);
    cJSON_free(text);

    return copy;
}

/*
 * The group of a multicast MBS group is named to the UDM by its ExtGroupId, whose pattern the UDM checks; the NEF has no rule to
 * make one of the ExternalGroupId of the AF, which has no pattern, so it takes only what already is one.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.3.5.2.
 */
static bool ext_group_id_is_valid(const char *id)
{
    const size_t prefix = strlen(EXT_GROUP_ID_PREFIX);
    const char *at = NULL;

    if (!id || strncmp(id, EXT_GROUP_ID_PREFIX, prefix))
        return false;
    at = strchr(id + prefix, '@');

    return at && at > id + prefix && at[1] && !strchr(at + 1, '@');
}

/* An MbsSessionId has a TMGI or an SSM */
static bool session_id_is_valid(const cJSON *id)
{
    return cJSON_IsObject(id) && (cJSON_IsObject(member(id, "tmgi")) || cJSON_IsObject(member(id, "ssm")));
}

/* A list of one or more strings */
static bool is_string_list(const cJSON *list)
{
    cJSON *item = NULL;

    if (!cJSON_IsArray(list) || cJSON_GetArraySize(list) < 1)
        return false;
    cJSON_ArrayForEach(item, list) {
        if (!cJSON_IsString(item) || !item->valuestring[0])
            return false;
    }

    return true;
}

/*
 * MbsSessAuthData: the group, its members when they are given, and the sessions it may join (1..N MBS Session IDs).
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.20.5.2.7.
 */
static int check_authorization(cJSON *auth, const char **detail, const char **cause)
{
    cJSON *list = NULL, *item = NULL, *ids = NULL;

    if (!cJSON_IsObject(auth))
        return bad_request(AUTH_DATA, detail, cause, "MANDATORY_IE_INCORRECT");

    item = member(auth, "extGroupId");
    if (!item)
        return bad_request(AUTH_DATA ".extGroupId", detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_IsString(item) || !ext_group_id_is_valid(item->valuestring))
        return bad_request(AUTH_DATA ".extGroupId", detail, cause, "MANDATORY_IE_INCORRECT");

    list = member(auth, "gpsisList");
    if (list) {
        if (!cJSON_IsObject(list) || !list->child)
            return bad_request(AUTH_DATA ".gpsisList", detail, cause, "MANDATORY_IE_INCORRECT");
        cJSON_ArrayForEach(item, list) {
            if (!cJSON_IsString(item) || !item->valuestring[0])
                return bad_request(AUTH_DATA ".gpsisList", detail, cause, "MANDATORY_IE_INCORRECT");
        }
    }

    list = member(auth, "mbsSessionIdList");
    if (!list)
        return bad_request(AUTH_DATA ".mbsSessionIdList", detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_IsObject(list))
        return bad_request(AUTH_DATA ".mbsSessionIdList", detail, cause, "MANDATORY_IE_INCORRECT");
    ids = member(list, "5mbsSessionIds");
    if (!ids)
        return bad_request(AUTH_DATA ".mbsSessionIdList.5mbsSessionIds", detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_IsArray(ids) || cJSON_GetArraySize(ids) < 1)
        return bad_request(AUTH_DATA ".mbsSessionIdList.5mbsSessionIds", detail, cause, "MANDATORY_IE_INCORRECT");
    cJSON_ArrayForEach(item, ids) {
        if (!session_id_is_valid(item))
            return bad_request(AUTH_DATA ".mbsSessionIdList.5mbsSessionIds", detail, cause, "MANDATORY_IE_INCORRECT");
    }

    return 0;
}

/*
 * MbsSessAssistInfo: 1..N MbsAssistanceInfo, each with the MBS Session ID and the list of the UEs eligible for assistance; with
 * no list all the UEs of the external group are, which the NEF can name only when the data names the group (mbsSessAuthData).
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.20.5.2.9; TS 29.503 V19.7.0, clause 6.5.6.2.27.
 */
static int check_assistance(cJSON *assist, bool group_known, const char **detail, const char **cause)
{
    cJSON *data = NULL, *item = NULL, *list = NULL;

    if (!cJSON_IsObject(assist))
        return bad_request(ASSIST_INFO, detail, cause, "MANDATORY_IE_INCORRECT");

    data = member(assist, "mbsSessAssistData");
    if (!data)
        return bad_request(ASSIST_INFO ".mbsSessAssistData", detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_IsArray(data) || cJSON_GetArraySize(data) < 1)
        return bad_request(ASSIST_INFO ".mbsSessAssistData", detail, cause, "MANDATORY_IE_INCORRECT");

    cJSON_ArrayForEach(item, data) {
        if (!cJSON_IsObject(item))
            return bad_request(ASSIST_INFO ".mbsSessAssistData", detail, cause, "MANDATORY_IE_INCORRECT");
        if (!member(item, "mbsSessionId"))
            return bad_request(ASSIST_INFO ".mbsSessAssistData.mbsSessionId", detail, cause, "MANDATORY_IE_MISSING");
        if (!session_id_is_valid(member(item, "mbsSessionId")))
            return bad_request(ASSIST_INFO ".mbsSessAssistData.mbsSessionId", detail, cause, "MANDATORY_IE_INCORRECT");
        list = member(item, "assistanceInfo");
        if (list) {
            if (!is_string_list(list))
                return bad_request(ASSIST_INFO ".mbsSessAssistData.assistanceInfo", detail, cause, "MANDATORY_IE_INCORRECT");
        } else if (!group_known) {
            return bad_request(ASSIST_INFO ".mbsSessAssistData.assistanceInfo", detail, cause, "MANDATORY_IE_MISSING");
        }
    }

    return 0;
}

/*
 * An MbsPpData carries the AF and what it provisions: the authorization (extGroupId, mbsSessionIdList) of a group, and with the
 * feature 5MBS2, which the AF names, the assistance information.
 * Basis: 3GPP TS 29.522 V19.7.0, clauses 4.4.29.4.2 and 4.4.29.4.3.
 */
int nef_pp_check_data(cJSON *doc, unsigned features, const char **detail, const char **cause)
{
    cJSON *auth = NULL, *assist = NULL;
    int status;

    ogs_assert(detail);
    ogs_assert(cause);
    *detail = NULL;
    *cause = NULL;

    if (!cJSON_IsObject(doc))
        return bad_request("MbsPpData", detail, cause, "MANDATORY_IE_INCORRECT");
    if (!member(doc, "afId"))
        return bad_request("afId", detail, cause, "MANDATORY_IE_MISSING");
    if (!cJSON_IsString(member(doc, "afId")))
        return bad_request("afId", detail, cause, "MANDATORY_IE_INCORRECT");
    if (member(doc, "suppFeat") && !cJSON_IsString(member(doc, "suppFeat")))
        return bad_request("suppFeat", detail, cause, "MANDATORY_IE_INCORRECT");

    auth = member(doc, AUTH_DATA);
    assist = member(doc, ASSIST_INFO);
    if (!auth && !assist)
        return bad_request(AUTH_DATA, detail, cause, "MANDATORY_IE_MISSING");

    if (auth && (status = check_authorization(auth, detail, cause)) != 0)
        return status;
    if (assist) {
        if (!(features & NEF_SESSION_FEAT_5MBS2))
            return bad_request("suppFeat", detail, cause, "MANDATORY_IE_INCORRECT");
        if ((status = check_assistance(assist, auth != NULL, detail, cause)) != 0)
            return status;
    }

    return 0;
}

int nef_pp_check_patch(cJSON *patch, const char **detail, const char **cause)
{
    static const char *const names[] = { AUTH_DATA, ASSIST_INFO, NULL };
    int i;

    ogs_assert(detail);
    ogs_assert(cause);
    *detail = NULL;
    *cause = NULL;

    if (!cJSON_IsObject(patch))
        return bad_request("MbsPpDataPatch", detail, cause, "MANDATORY_IE_INCORRECT");
    for (i = 0; names[i]; i++) {
        cJSON *item = member(patch, names[i]);

        if (item && !cJSON_IsNull(item) && !cJSON_IsObject(item))
            return bad_request(names[i], detail, cause, "MANDATORY_IE_INCORRECT");
    }

    return 0;
}

/*
 * The NEF keeps what it serves: the MTC provider belongs to the feature enNB1 of the API, which it does not support, and the
 * features are those negotiated, kept apart.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.20.6.
 */
char *nef_pp_stored(cJSON *doc)
{
    static const char *const names[] = { "afId", AUTH_DATA, ASSIST_INFO, NULL };
    cJSON *copy = NULL;
    char *text = NULL;
    int i;

    if (!cJSON_IsObject(doc))
        return NULL;

    copy = cJSON_CreateObject();
    ogs_assert(copy);
    for (i = 0; names[i]; i++) {
        cJSON *item = member(doc, names[i]);

        if (item)
            cJSON_AddItemToObject(copy, names[i], cJSON_Duplicate(item, 1));
    }
    text = print_json(copy);
    cJSON_Delete(copy);

    return text;
}

char *nef_pp_apply_patch(const char *stored_text, cJSON *patch)
{
    static const char *const names[] = { AUTH_DATA, ASSIST_INFO, NULL };
    cJSON *doc = stored_text ? cJSON_Parse(stored_text) : NULL;
    char *text = NULL;
    int i;

    if (!cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        return NULL;
    }

    /* only the two attributes of MbsPpDataPatch are the patch's; RFC 7386 merges what they hold */
    for (i = 0; patch && names[i]; i++) {
        cJSON *item = member(patch, names[i]);

        if (!item)
            continue;
        if (cJSON_IsNull(item)) {
            cJSON_DeleteItemFromObjectCaseSensitive(doc, names[i]);
        } else {
            cJSON *old = cJSON_DetachItemFromObjectCaseSensitive(doc, names[i]);

            cJSON_AddItemToObject(doc, names[i], nef_json_merge_patch(old, item));
        }
    }
    text = print_json(doc);
    cJSON_Delete(doc);

    return text;
}

char *nef_pp_af_data(const char *stored_text, unsigned features, bool af_named)
{
    cJSON *doc = stored_text ? cJSON_Parse(stored_text) : NULL;
    char *text = NULL;

    if (!cJSON_IsObject(doc)) {
        cJSON_Delete(doc);
        return NULL;
    }
    if (af_named) {
        char feat[16];

        snprintf(feat, sizeof(feat), "%x", features);
        cJSON_AddStringToObject(doc, "suppFeat", feat);
    }
    text = print_json(doc);
    cJSON_Delete(doc);

    return text;
}

/* ---------------------------------------------------------------- the plan */

/* The step that sets or, with a NULL \p value, removes \p name in the pp-data of \p ue_id (a ueId or the ExtGroupId) */
static void add_pp_step(cJSON *steps, const char *ue_id, const char *name, const cJSON *value)
{
    cJSON *step = cJSON_CreateObject(), *patch = cJSON_CreateObject();

    ogs_assert(step && patch);
    if (value)
        cJSON_AddItemToObject(patch, name, cJSON_Duplicate(value, 1));
    else
        cJSON_AddNullToObject(patch, name);
    cJSON_AddStringToObject(step, "u", ue_id);
    cJSON_AddItemToObject(step, "p", patch);
    cJSON_AddItemToArray(steps, step);
}

/* The step that makes the group have \p gpsis (the values of the map of the AF) as members */
static void add_group_step(cJSON *steps, const char *group_id, const cJSON *gpsis_map)
{
    cJSON *step = cJSON_CreateObject(), *members = cJSON_CreateArray(), *item = NULL;

    ogs_assert(step && members);
    cJSON_ArrayForEach(item, gpsis_map) {
        if (cJSON_IsString(item))
            cJSON_AddItemToArray(members, cJSON_CreateString(item->valuestring));
    }
    cJSON_AddStringToObject(step, "g", group_id);
    cJSON_AddItemToObject(step, "m", members);
    cJSON_AddItemToArray(steps, step);
}

static bool item_in(const cJSON *items, const cJSON *item)
{
    cJSON *other = NULL;

    cJSON_ArrayForEach(other, items) {
        if (cJSON_Compare(other, item, true))
            return true;
    }

    return false;
}

static bool string_in(const cJSON *list, const char *value)
{
    cJSON *item = NULL;

    cJSON_ArrayForEach(item, list) {
        if (cJSON_IsString(item) && !strcmp(item->valuestring, value))
            return true;
    }

    return false;
}

/*
 * A data set that is the same in the data before and after needs nothing again: when it has a list of UEs the group does not matter
 * (the UDM resolves the UEs), without it the group is the target, so it has to be the same.
 */
static bool item_unchanged(const cJSON *item, const cJSON *items_other, const char *group_before, const char *group_after)
{
    if (!item_in(items_other, item))
        return false;

    return member(item, "assistanceInfo") != NULL || (group_before && group_after && !strcmp(group_before, group_after));
}

/* Whether a data set of \p items_after that changes gives \p gpsi the assistance information, so that it is not removed first */
static bool gpsi_set_after(const cJSON *items_after, const cJSON *items_before, const char *group_before, const char *group_after,
        const char *gpsi)
{
    cJSON *item = NULL;

    cJSON_ArrayForEach(item, items_after) {
        if (!item_unchanged(item, items_before, group_before, group_after) && string_in(member(item, "assistanceInfo"), gpsi))
            return true;
    }

    return false;
}

/*
 * The steps that bring the UDM from the data before to the data after: what the AF no longer provisions is removed, the members
 * of the group are given when the request carries them, and the new authorization and assistance information are set.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.4.2.
 */
char *nef_pp_plan(const char *method, const char *old_text, const char *new_text, bool members_given)
{
    cJSON *before = old_text ? cJSON_Parse(old_text) : NULL, *after = new_text ? cJSON_Parse(new_text) : NULL;
    cJSON *plan = NULL, *steps = NULL, *item = NULL, *items_before = NULL, *items_after = NULL, *auth_before = NULL, *auth_after = NULL;
    const char *af = NULL, *group_before = NULL, *group_after = NULL;
    char *text = NULL;
    bool deleting;

    if (!method || (strcmp(method, NEF_PP_METHOD_CREATE) && strcmp(method, NEF_PP_METHOD_REPLACE) &&
                    strcmp(method, NEF_PP_METHOD_MODIFY) && strcmp(method, NEF_PP_METHOD_DELETE)))
        goto done;
    deleting = !strcmp(method, NEF_PP_METHOD_DELETE);
    if (deleting ? (new_text || !cJSON_IsObject(before)) : !cJSON_IsObject(after))
        goto done;
    if (before && !cJSON_IsObject(before))
        goto done;
    af = string_of(deleting ? before : after, "afId");
    if (!af)
        goto done;

    auth_before = member(before, AUTH_DATA);
    auth_after = member(after, AUTH_DATA);
    group_before = string_of(auth_before, "extGroupId");
    group_after = string_of(auth_after, "extGroupId");
    items_before = member(member(before, ASSIST_INFO), "mbsSessAssistData");
    items_after = member(member(after, ASSIST_INFO), "mbsSessAssistData");

    steps = cJSON_CreateArray();
    ogs_assert(steps);

    /* what the AF provisioned before and no longer does */
    if (group_before && (!group_after || strcmp(group_before, group_after)))
        add_pp_step(steps, group_before, PP_AUTH, NULL);
    cJSON_ArrayForEach(item, items_before) {
        cJSON *list = member(item, "assistanceInfo"), *gpsi = NULL;

        if (item_unchanged(item, items_after, group_before, group_after))
            continue;
        if (list) {
            /* the UEs of the list, but not those that a data set that is new gives its own */
            cJSON_ArrayForEach(gpsi, list) {
                if (cJSON_IsString(gpsi) && !gpsi_set_after(items_after, items_before, group_before, group_after, gpsi->valuestring))
                    add_pp_step(steps, gpsi->valuestring, PP_ASSIST, NULL);
            }
        } else if (group_before) {
            add_pp_step(steps, group_before, PP_ASSIST, NULL);
        }
    }

    /* the members, when the request gives them: the group is there before the pp-data of the group is */
    if (!deleting && members_given && group_after && cJSON_IsObject(member(auth_after, "gpsisList")))
        add_group_step(steps, group_after, member(auth_after, "gpsisList"));

    /* what the AF provisions now */
    if (group_after && (!group_before || strcmp(group_before, group_after) ||
                        !cJSON_Compare(member(auth_before, "mbsSessionIdList"), member(auth_after, "mbsSessionIdList"), true)))
        add_pp_step(steps, group_after, PP_AUTH, member(auth_after, "mbsSessionIdList"));
    cJSON_ArrayForEach(item, items_after) {
        cJSON *list = member(item, "assistanceInfo"), *gpsi = NULL;

        if (item_unchanged(item, items_before, group_before, group_after))
            continue;
        if (list && !group_after) {
            cJSON_ArrayForEach(gpsi, list) {
                cJSON *one = cJSON_CreateObject(), *only = cJSON_CreateArray();

                ogs_assert(one && only);
                cJSON_AddItemToObject(one, "mbsSessionId", cJSON_Duplicate(member(item, "mbsSessionId"), 1));
                cJSON_AddItemToArray(only, cJSON_CreateString(gpsi->valuestring));
                cJSON_AddItemToObject(one, "assistanceInfo", only);
                add_pp_step(steps, gpsi->valuestring, PP_ASSIST, one);
                cJSON_Delete(one);
            }
        } else if (group_after) {
            add_pp_step(steps, group_after, PP_ASSIST, item);
        }
    }

    plan = cJSON_CreateObject();
    ogs_assert(plan);
    cJSON_AddStringToObject(plan, "method", method);
    cJSON_AddStringToObject(plan, "af", af);
    if (deleting)
        cJSON_AddNullToObject(plan, "new");
    else
        cJSON_AddItemToObject(plan, "new", cJSON_Duplicate(after, 1));
    cJSON_AddItemToObject(plan, "steps", steps);
    steps = NULL;
    text = print_json(plan);

done:
    cJSON_Delete(plan);
    cJSON_Delete(steps);
    cJSON_Delete(before);
    cJSON_Delete(after);

    return text;
}

char *nef_pp_plan_new(const char *plan)
{
    cJSON *doc = plan ? cJSON_Parse(plan) : NULL, *item = member(doc, "new");
    char *text = cJSON_IsObject(item) ? print_json(item) : NULL;

    cJSON_Delete(doc);

    return text;
}

const char *nef_pp_plan_method(const char *plan)
{
    static const char *const methods[] = {
        NEF_PP_METHOD_CREATE, NEF_PP_METHOD_REPLACE, NEF_PP_METHOD_MODIFY, NEF_PP_METHOD_DELETE, NULL
    };
    cJSON *doc = plan ? cJSON_Parse(plan) : NULL;
    const char *name = string_of(doc, "method"), *found = NULL;
    int i;

    for (i = 0; name && methods[i]; i++) {
        if (!strcmp(name, methods[i]))
            found = methods[i];
    }
    cJSON_Delete(doc);

    return found;
}

/* ---------------------------------------------------------------- the requests to the UDM */

void nef_pp_request_clear(nef_pp_request_t *request)
{
    if (request->method)
        ogs_free(request->method);
    if (request->resource)
        ogs_free(request->resource);
    if (request->res_id)
        ogs_free(request->res_id);
    if (request->content_type)
        ogs_free(request->content_type);
    if (request->body)
        ogs_free(request->body);
    if (request->af_instance_id)
        ogs_free(request->af_instance_id);
    memset(request, 0, sizeof(*request));
}

static char *dup_string(const char *text)
{
    char *copy = text ? ogs_strdup(text) : NULL;

    ogs_assert(!text || copy);

    return copy;
}

/*
 * The group is looked up before it is made: the members are modified when it exists (the list replaces the one the UDM has), the
 * group is created when it does not.
 * Basis: 3GPP TS 29.503 V19.7.0, clauses 5.6.2.5.4, 5.6.2.3.4 and 5.6.2.2.6.
 */
static void group_request(nef_pp_request_t *request, const char *group_id, const cJSON *members, const char *af, const char *method)
{
    cJSON *doc = cJSON_CreateObject();

    ogs_assert(doc);
    request->method = dup_string(method);
    request->resource = dup_string(GROUP_RESOURCE);
    request->res_id = dup_string(group_id);
    if (members) {
        cJSON_AddItemToObject(doc, "multicastGroupMemb", cJSON_Duplicate(members, 1));
        cJSON_AddStringToObject(doc, "afInstanceId", af);
        request->body = print_json(doc);
        request->content_type = dup_string(!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) ? OGS_SBI_CONTENT_MERGE_PATCH_TYPE :
                OGS_SBI_CONTENT_JSON_TYPE);
    }
    cJSON_Delete(doc);
}

/*
 * The PpData of the group or of the UE is modified with a JSON Merge Patch, and the AF is named for the authorization.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.3.2.3.1.
 */
static void pp_data_request(nef_pp_request_t *request, const char *ue_id, const cJSON *patch, const char *af)
{
    request->method = dup_string(OGS_SBI_HTTP_METHOD_PATCH);
    request->resource = dup_string(ue_id);
    request->res_id = dup_string(PP_DATA_RESOURCE);
    request->body = print_json(patch);
    request->content_type = dup_string(OGS_SBI_CONTENT_MERGE_PATCH_TYPE);
    request->af_instance_id = dup_string(af);
}

nef_pp_action_e nef_pp_step(const char *plan, unsigned *cursor, int status, nef_pp_request_t *request)
{
    cJSON *doc = plan ? cJSON_Parse(plan) : NULL, *steps = member(doc, "steps"), *step = NULL;
    const char *af = string_of(doc, "af"), *group_id = NULL;
    unsigned index = *cursor >> 2, sub = *cursor & 3;
    nef_pp_action_e action = NEF_PP_FAIL;

    if (!cJSON_IsArray(steps) || !af)
        goto done;

    if (sub) {
        /* the answer to the request of the step */
        step = cJSON_GetArrayItem(steps, index);
        if (!step)
            goto done;
        if (member(step, "g")) {
            group_id = string_of(step, "g");
            if (sub == 1) {
                if (status != OGS_SBI_HTTP_STATUS_OK && status != OGS_SBI_HTTP_STATUS_NOT_FOUND)
                    goto done;
                group_request(request, group_id, member(step, "m"), af,
                        status == OGS_SBI_HTTP_STATUS_OK ? OGS_SBI_HTTP_METHOD_PATCH : OGS_SBI_HTTP_METHOD_PUT);
                *cursor = (index << 2) | 2;
                action = NEF_PP_SEND;
                goto done;
            }
            if (status != OGS_SBI_HTTP_STATUS_OK && status != OGS_SBI_HTTP_STATUS_CREATED &&
                status != OGS_SBI_HTTP_STATUS_NO_CONTENT)
                goto done;
        } else if (status != OGS_SBI_HTTP_STATUS_OK && status != OGS_SBI_HTTP_STATUS_NO_CONTENT) {
            goto done;
        }
        index++;
    }

    step = cJSON_GetArrayItem(steps, index);
    if (!step) {
        *cursor = index << 2;
        action = NEF_PP_DONE;
        goto done;
    }
    if (member(step, "g"))
        group_request(request, string_of(step, "g"), NULL, af, OGS_SBI_HTTP_METHOD_GET);
    else
        pp_data_request(request, string_of(step, "u"), member(step, "p"), af);
    *cursor = (index << 2) | 1;
    action = NEF_PP_SEND;

done:
    cJSON_Delete(doc);

    return action;
}

/* ---------------------------------------------------------------- the resources */

static void send_error(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, int status, const char *title,
        const char *detail, const char *cause)
{
    ogs_error("%s [%d]: %s", title, status, detail ? detail : "");
    ogs_assert(true == nef_relay_send_error(stream, status, message, title, detail, cause));
}

/* {apiRoot}/3gpp-mbs-session/v1/mbs-pp/{mbsPpId} */
static char *resource_uri(ogs_sbi_stream_t *stream, const char *res_id)
{
    ogs_sbi_server_t *server = ogs_sbi_server_from_stream(stream);
    ogs_sbi_header_t h;

    ogs_assert(server);

    memset(&h, 0, sizeof(h));
    h.service.name = (char *)NEF_API_NAME_MBS_SESSION;
    h.api.version = (char *)OGS_SBI_API_V1;
    h.resource.component[0] = (char *)NEF_RESOURCE_NAME_MBS_PP;
    h.resource.component[1] = (char *)res_id;

    return ogs_sbi_server_uri(server, &h);
}

/* The request of the plan to the UDM: Nudm_ParameterProvision */
static ogs_sbi_request_t *build_udm_request(nef_res_t *res, void *data)
{
    nef_pp_request_t *request = data;
    nef_relay_t relay;

    memset(&relay, 0, sizeof(relay));
    relay.method = request->method;
    relay.service_name = OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_pp);
    relay.resource = request->resource;
    relay.res_id = request->res_id;
    relay.content_type = request->content_type;
    relay.body = request->body;
    if (request->af_instance_id) {
        relay.query_name = AF_INSTANCE_ID;
        relay.query_value = request->af_instance_id;
    }

    return nef_relay_build_request(res, &relay);
}

static bool busy(const nef_res_t *res)
{
    return res->phase != 0;
}

/* The plan of the resource ends: what it left is dropped; a resource that was being created goes with it */
static void end_plan(nef_res_t *res)
{
    if (res->pending_body) {
        ogs_free(res->pending_body);
        res->pending_body = NULL;
    }
    res->phase = 0;
    if (!res->body)
        nef_res_remove(res);
}

static void send_data(ogs_sbi_stream_t *stream, nef_res_t *res, int status, const char *location)
{
    char *text = nef_pp_af_data(res->body, res->supp_feat, res->supp_feat_given);

    ogs_assert(text);
    nef_relay_send(stream, status, NULL, location, text);
    ogs_free(text);
}

/* Every step of the plan is taken: what the NEF keeps is what the plan led to, and the AF is answered */
static void finish(nef_res_t *res, ogs_sbi_stream_t *stream)
{
    const char *method = nef_pp_plan_method(res->pending_body);
    char *data = nef_pp_plan_new(res->pending_body), *location = NULL;
    cJSON *doc = cJSON_Parse(res->pending_body);
    const char *af = string_of(doc, "af");

    if (!method) {
        ogs_error("The plan of the MBS Parameters Provisioning is not valid");
        cJSON_Delete(doc);
        if (stream)
            send_error(stream, NULL, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "Internal error", NULL, NULL);
        end_plan(res);
        return;
    }

    /*
     * A deletion is answered 204 once the UDM has taken the provisioned data away; the other operations answer with the resource.
     * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.4.2.
     */
    if (!strcmp(method, NEF_PP_METHOD_DELETE)) {
        if (stream)
            nef_relay_send(stream, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL, NULL, NULL);
        cJSON_Delete(doc);
        nef_res_remove(res);
        return;
    }

    ogs_assert(data);
    nef_res_set_body(res, data);
    ogs_free(data);
    if (af) {
        if (res->af_id)
            ogs_free(res->af_id);
        res->af_id = ogs_strdup(af);
        ogs_assert(res->af_id);
    }
    res->supp_feat = res->pending_features;
    res->supp_feat_given = res->pending_features_given;
    cJSON_Delete(doc);
    ogs_free(res->pending_body);
    res->pending_body = NULL;
    res->phase = 0;

    if (!stream)
        return;
    if (!strcmp(method, NEF_PP_METHOD_CREATE)) {
        location = resource_uri(stream, res->res_id);
        ogs_assert(location);
        send_data(stream, res, OGS_SBI_HTTP_STATUS_CREATED, location);
        ogs_free(location);
    } else {
        send_data(stream, res, OGS_SBI_HTTP_STATUS_OK, NULL);
    }
}

/*
 * The next step of the plan, after the answer \p response of the UDM to the request before it (NULL at the start).
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.4.2.
 */
static void run(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    unsigned cursor = res->phase ? res->phase - 1 : 0;
    nef_pp_request_t request;
    nef_pp_action_e action;

    memset(&request, 0, sizeof(request));
    action = nef_pp_step(res->pending_body, &cursor, response ? response->status : 0, &request);

    switch (action) {
    case NEF_PP_DONE:
        finish(res, stream);
        break;

    case NEF_PP_SEND:
        res->phase = cursor + 1;
        if (nef_sbi_discover_and_send(OpenAPI_service_name_nudm_pp, NULL, build_udm_request, res, stream, &request) != OGS_OK)
            end_plan(res);
        break;

    case NEF_PP_FAIL:
        /* the UDM refused or failed: its answer is the AF's, with its cause; what it did before is not undone */
        if (response && stream)
            nef_relay_producer_error(stream, response);
        else if (stream)
            send_error(stream, NULL, NEF_HTTP_STATUS_BAD_GATEWAY, "Invalid answer of the UDM", "MBS Parameters Provisioning", NULL);
        ogs_warn("The provisioning of the MBS parameters stopped at the UDM [%d]; the steps before it are not undone",
                response ? response->status : 0);
        end_plan(res);
        break;
    }
    nef_pp_request_clear(&request);
}

void nef_pp_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response)
{
    if (!res->pending_body) {
        ogs_error("The answer of the UDM is for a plan that has already gone");
        return;
    }
    run(res, stream, response);
}

void nef_pp_request_timeout(nef_res_t *res)
{
    if (res->kind == NEF_RES_MBS_PP)
        end_plan(res);
}

/* The MbsPpData of the AF: the features it names, whether it names any, and the check of its content */
static int read_data(cJSON *doc, unsigned *features, bool *named, const char **detail, const char **cause)
{
    cJSON *supp = member(doc, "suppFeat");

    *named = cJSON_IsString(supp);
    *features = *named ? nef_session_negotiate(supp->valuestring) : 0;

    return nef_pp_check_data(doc, *features, detail, cause);
}

static bool members_of(cJSON *doc)
{
    return cJSON_IsObject(member(member(doc, AUTH_DATA), "gpsisList"));
}

/* The plan is started for \p res; its first step may be the last */
static void start(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, char *plan)
{
    if (!plan) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "No plan for the request", NULL, NULL);
        end_plan(res);
        return;
    }
    res->pending_body = plan;
    res->phase = 0;
    run(res, stream, NULL);
}

/*
 * The AF creates the provisioning: it is checked, and the UDM provisions what it holds.
 * Basis: 3GPP TS 29.522 V19.7.0, clauses 4.4.29.4.2 and 4.4.29.4.3.
 */
static void handle_create(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    unsigned features = 0;
    bool named = false;
    nef_res_t *res = NULL;
    char *stored = NULL;
    int status = read_data(doc, &features, &named, &detail, &cause);

    if (status) {
        cJSON_Delete(doc);
        send_error(stream, message, status, cause && !strcmp(cause, "MANDATORY_IE_MISSING") ? "Mandatory attribute missing" :
                "Invalid request body", detail, cause);
        return;
    }
    if (!nef_af_is_authorized(string_of(doc, "afId"))) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not authorized", NULL, NULL);
        return;
    }
    res = nef_res_add(NEF_RES_MBS_PP, NULL, NULL);
    if (!res) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "Too many resources", NULL, NULL);
        return;
    }
    res->pending_features = features;
    res->pending_features_given = named;
    stored = nef_pp_stored(doc);
    ogs_assert(stored);
    start(res, stream, message, nef_pp_plan(NEF_PP_METHOD_CREATE, NULL, stored, members_of(doc)));
    ogs_free(stored);
    cJSON_Delete(doc);
}

/* The AF replaces the data of the resource: what differs from the data the NEF holds is provisioned */
static void handle_replace(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *doc = request->http.content ? cJSON_Parse(request->http.content) : NULL;
    unsigned features = 0;
    bool named = false;
    char *stored = NULL;
    int status = read_data(doc, &features, &named, &detail, &cause);

    if (status) {
        cJSON_Delete(doc);
        send_error(stream, message, status, cause && !strcmp(cause, "MANDATORY_IE_MISSING") ? "Mandatory attribute missing" :
                "Invalid request body", detail, cause);
        return;
    }
    if (!nef_af_is_authorized(string_of(doc, "afId"))) {
        cJSON_Delete(doc);
        send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not authorized", NULL, NULL);
        return;
    }
    res->pending_features = features;
    res->pending_features_given = named;
    stored = nef_pp_stored(doc);
    ogs_assert(stored);
    start(res, stream, message, nef_pp_plan(NEF_PP_METHOD_REPLACE, res->body, stored, members_of(doc)));
    ogs_free(stored);
    cJSON_Delete(doc);
}

/* The AF modifies the data of the resource with an MbsPpDataPatch; the data it leads to is checked as a whole */
static void handle_modify(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *detail = NULL, *cause = NULL;
    cJSON *patch = request->http.content ? cJSON_Parse(request->http.content) : NULL, *merged = NULL;
    char *merged_text = NULL;
    int status = nef_pp_check_patch(patch, &detail, &cause);

    if (!status) {
        merged_text = nef_pp_apply_patch(res->body, patch);
        merged = merged_text ? cJSON_Parse(merged_text) : NULL;
        status = merged ? nef_pp_check_data(merged, res->supp_feat, &detail, &cause) : OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR;
    }
    if (status) {
        cJSON_Delete(patch);
        cJSON_Delete(merged);
        if (merged_text)
            ogs_free(merged_text);
        send_error(stream, message, status, cause && !strcmp(cause, "MANDATORY_IE_MISSING") ? "Mandatory attribute missing" :
                "Invalid request body", detail, cause);
        return;
    }

    res->pending_features = res->supp_feat;
    res->pending_features_given = res->supp_feat_given;
    start(res, stream, message, nef_pp_plan(NEF_PP_METHOD_MODIFY, res->body, merged_text,
                cJSON_IsObject(member(member(patch, AUTH_DATA), "gpsisList"))));
    ogs_free(merged_text);
    cJSON_Delete(merged);
    cJSON_Delete(patch);
}

/*
 * The collection holds every provisioning the NEF manages; one that is being created, with nothing provisioned yet, is not there, and
 * with none the collection is empty.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 5.20.2.6.3.1.
 */
char *nef_pp_collection(void)
{
    cJSON *array = cJSON_CreateArray();
    nef_res_t *res = NULL;
    char *text = NULL;

    ogs_assert(array);
    ogs_list_for_each(&nef_self()->res_list[NEF_RES_MBS_PP], res) {
        char *data = res->body ? nef_pp_af_data(res->body, res->supp_feat, res->supp_feat_given) : NULL;

        if (data) {
            cJSON_AddItemToArray(array, cJSON_Parse(data));
            ogs_free(data);
        }
    }
    text = print_json(array);
    cJSON_Delete(array);

    return text;
}

static void handle_collection_get(ogs_sbi_stream_t *stream)
{
    char *text = nef_pp_collection();

    nef_relay_send(stream, OGS_SBI_HTTP_STATUS_OK, NULL, NULL, text);
    ogs_free(text);
}

/*
 * The collection: GET gives the resources the NEF manages, POST creates one. An individual resource: GET, PUT, PATCH and DELETE;
 * the later requests are for the AF that created it.
 * Basis: 3GPP TS 29.522 V19.7.0, clauses 5.20.2.6.3 and 5.20.2.7.3.
 */
void nef_pp_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request)
{
    const char *method = message->h.method;
    const char *seg0 = message->h.resource.component[0], *seg1 = message->h.resource.component[1];
    nef_res_t *res = NULL;

    ogs_assert(stream);

    if (!seg0 || strcmp(seg0, NEF_RESOURCE_NAME_MBS_PP) || message->h.resource.component[2]) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Invalid resource name", seg0,
                "RESOURCE_URI_STRUCTURE_NOT_FOUND");
        return;
    }

    if (!seg1) {
        if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET))
            handle_collection_get(stream);
        else if (!strcmp(method, OGS_SBI_HTTP_METHOD_POST))
            handle_create(stream, message, request);
        else
            send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", method, NULL);
        return;
    }

    if (strcmp(method, OGS_SBI_HTTP_METHOD_GET) && strcmp(method, OGS_SBI_HTTP_METHOD_PUT) &&
        strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) && strcmp(method, OGS_SBI_HTTP_METHOD_DELETE)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", method, NULL);
        return;
    }
    res = nef_res_find(NEF_RES_MBS_PP, seg1);
    if (!res || !res->body) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Not found", message->h.uri, NULL);
        return;
    }
    if (!nef_af_is_authorized(res->af_id)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_FORBIDDEN, "AF not authorized", NULL, NULL);
        return;
    }
    if (!strcmp(method, OGS_SBI_HTTP_METHOD_GET)) {
        send_data(stream, res, OGS_SBI_HTTP_STATUS_OK, NULL);
        return;
    }
    /* a request while the UDM has not answered the one before is not taken */
    if (busy(res)) {
        send_error(stream, message, OGS_SBI_HTTP_STATUS_SERVICE_UNAVAILABLE, "A request for the resource is being served", NULL, NULL);
        return;
    }

    if (!strcmp(method, OGS_SBI_HTTP_METHOD_PUT)) {
        handle_replace(res, stream, message, request);
    } else if (!strcmp(method, OGS_SBI_HTTP_METHOD_PATCH)) {
        handle_modify(res, stream, message, request);
    } else {
        res->pending_features = res->supp_feat;
        res->pending_features_given = res->supp_feat_given;
        start(res, stream, message, nef_pp_plan(NEF_PP_METHOD_DELETE, res->body, NULL, false));
    }
}
