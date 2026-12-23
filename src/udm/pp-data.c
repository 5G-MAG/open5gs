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

#include "pp-data.h"

#define MBS_ASSISTANCE_INFO "mbsAssistanceInfo"
#define MBS_AUTHORIZATION_INFO "5mbsAuthorizationInfo"

void udm_pp_data_plan_clear(udm_pp_data_plan_t *plan)
{
    int i;

    if (!plan) return;
    for (i = 0; i < plan->num_of_items; i++) {
        ogs_free(plan->items[i].ue_id);
        ogs_free(plan->items[i].patch);
    }
    if (plan->items) ogs_free(plan->items);
    for (i = 0; i < plan->num_of_assist_list; i++)
        ogs_free(plan->assist_list[i]);
    if (plan->assist_list) ogs_free(plan->assist_list);
    if (plan->ue_id) ogs_free(plan->ue_id);
    if (plan->group_id) ogs_free(plan->group_id);
    if (plan->assist_json) ogs_free(plan->assist_json);
    if (plan->auth_json) ogs_free(plan->auth_json);
    memset(plan, 0, sizeof(*plan));
}

static void answer_error(udm_mbs_group_answer_t *answer, int status, const char *title, const char *cause, const char *param)
{
    udm_mbs_group_answer_clear(answer);
    answer->status = status;
    answer->title = title;
    answer->cause = cause;
    if (param) answer->invalid_param = ogs_strdup(param);
}

static void answer_status(udm_mbs_group_answer_t *answer, int status)
{
    udm_mbs_group_answer_clear(answer);
    answer->status = status;
}

static bool has_type(const char *content_type, const char *type)
{
    return content_type && strncmp(content_type, type, strlen(type)) == 0;
}

/*
 * A UE id (SUPI or GPSI) or an ExtGroupId that goes into the path of a request to the UDR: letters, digits and - . _ @ only, so
 * that nothing of it can change the path. (Assumption A-ID.)
 */
static bool id_is_safe(const char *id)
{
    size_t i, n = id ? strlen(id) : 0;

    if (n == 0 || n > 256) return false;
    for (i = 0; i < n; i++)
        if (!isalnum((unsigned char)id[i]) && !strchr("-._@", id[i])) return false;
    return true;
}

/* An MbsSessionId has a TMGI or an SSM (TS 29.571 clause 5.9.4.1) */
static bool session_id_is_valid(const cJSON *session)
{
    return cJSON_IsObject(session) &&
            (cJSON_GetObjectItemCaseSensitive(session, "tmgi") || cJSON_GetObjectItemCaseSensitive(session, "ssm"));
}

/*
 * The mbsAssistanceInfo (MbsAssistanceInfo of TS 29.503 clause 6.5.6.2.27): mbsSessionId is mandatory and has a tmgi or an ssm,
 * assistanceInfo is a list of 1..N GPSIs. For a group the list gives the UEs that the update is for.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.6.2.27.
 */
static bool check_assist(cJSON *info, udm_pp_data_plan_t *plan, udm_mbs_group_answer_t *answer)
{
    cJSON *session = cJSON_GetObjectItemCaseSensitive(info, "mbsSessionId"), *list, *gpsi;

    if (!session) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "mbsSessionId is mandatory", "MANDATORY_IE_MISSING",
                "/" MBS_ASSISTANCE_INFO "/mbsSessionId");
        return false;
    }
    if (!session_id_is_valid(session)) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "mbsSessionId has a tmgi or an ssm", "MANDATORY_IE_INCORRECT",
                "/" MBS_ASSISTANCE_INFO "/mbsSessionId");
        return false;
    }
    list = cJSON_GetObjectItemCaseSensitive(info, "assistanceInfo");
    if (!list)
        return true;
    if (!cJSON_IsArray(list) || cJSON_GetArraySize(list) < 1) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "assistanceInfo is a list of at least one GPSI",
                "OPTIONAL_IE_INCORRECT", "/" MBS_ASSISTANCE_INFO "/assistanceInfo");
        return false;
    }
    cJSON_ArrayForEach(gpsi, list) {
        if (!cJSON_IsString(gpsi) || !id_is_safe(gpsi->valuestring)) {
            answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "A member of assistanceInfo is not a GPSI",
                    "OPTIONAL_IE_INCORRECT", "/" MBS_ASSISTANCE_INFO "/assistanceInfo");
            return false;
        }
        plan->assist_list = ogs_realloc(plan->assist_list, (plan->num_of_assist_list + 1) * sizeof(char *));
        ogs_assert(plan->assist_list);
        plan->assist_list[plan->num_of_assist_list++] = ogs_strdup(gpsi->valuestring);
    }
    return true;
}

/*
 * The 5mbsAuthorizationInfo (5MbsAuthorizationInfo of TS 29.503 clause 6.5.6.2.22): 5mbsSessionIds is mandatory, a list of 1..N MBS
 * Session IDs, each with a tmgi or an ssm.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.6.2.22.
 */
static bool check_auth(cJSON *info, udm_mbs_group_answer_t *answer)
{
    cJSON *list = cJSON_GetObjectItemCaseSensitive(info, "5mbsSessionIds"), *session;

    if (!list) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "5mbsSessionIds is mandatory", "MANDATORY_IE_MISSING",
                "/" MBS_AUTHORIZATION_INFO "/5mbsSessionIds");
        return false;
    }
    if (!cJSON_IsArray(list) || cJSON_GetArraySize(list) < 1) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "5mbsSessionIds is a list of at least one MBS Session ID",
                "MANDATORY_IE_INCORRECT", "/" MBS_AUTHORIZATION_INFO "/5mbsSessionIds");
        return false;
    }
    cJSON_ArrayForEach(session, list) {
        if (!session_id_is_valid(session)) {
            answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "A member of 5mbsSessionIds has a tmgi or an ssm",
                    "MANDATORY_IE_INCORRECT", "/" MBS_AUTHORIZATION_INFO "/5mbsSessionIds");
            return false;
        }
    }
    return true;
}

/*
 * The attribute of the request: null removes it, an object is checked by check, anything else is not the attribute. The JSON of
 * the value is kept (NULL for null).
 */
static bool read_attribute(cJSON *item, const char *name, bool *present, char **json, udm_mbs_group_answer_t *answer,
        bool (*check)(cJSON *value, udm_pp_data_plan_t *plan, udm_mbs_group_answer_t *answer), udm_pp_data_plan_t *plan)
{
    cJSON *value = cJSON_GetObjectItemCaseSensitive(item, name);
    char *param;

    if (!value) return true;
    *present = true;
    if (cJSON_IsNull(value)) return true;
    if (!cJSON_IsObject(value)) {
        param = ogs_msprintf("/%s", name);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The attribute is not the type of its definition",
                "MANDATORY_IE_INCORRECT", param);
        ogs_free(param);
        return false;
    }
    if (!check(value, plan, answer)) return false;
    *json = cJSON_PrintUnformatted(value);
    return true;
}

static bool check_auth_value(cJSON *value, udm_pp_data_plan_t *plan, udm_mbs_group_answer_t *answer)
{
    (void)plan;
    return check_auth(value, answer);
}

/*
 * The PATCH of the pp-data of a UE or of a group: the content type is merge-patch, the AF is checked when there is an AF Instance
 * ID (and when the UDM is configured to, assumption A-AF), and the attributes that the UDM updates are mbsAssistanceInfo and
 * 5mbsAuthorizationInfo. Another attribute of PpData is not updated by this UDM: the request is refused as a whole (assumption
 * A-ATTR, the specification has no rule for an attribute that the UDM does not handle).
 * Basis: 3GPP TS 29.503 V19.7.0, clauses 5.6.2.2.2 and 6.5.3.2.3.1.
 */
bool udm_pp_data_request(const udm_mbs_group_config_t *config, const char *method, const char *ue_id,
        const char *content_type, const char *body, const char *af_instance_id, udm_pp_data_plan_t *plan,
        udm_mbs_group_answer_t *answer)
{
    cJSON *item = NULL, *member;
    char *param;
    int count = 0;

    ogs_assert(config && plan && answer);
    memset(plan, 0, sizeof(*plan));
    memset(answer, 0, sizeof(*answer));

    if (!method || strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) != 0) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", NULL, NULL);
        return false;
    }
    if (!id_is_safe(ue_id)) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "ueId does not match its pattern", "MANDATORY_IE_INCORRECT", NULL);
        return false;
    }
    if (!has_type(content_type, "application/merge-patch+json")) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_UNSUPPORTED_MEDIA_TYPE, "The body of a PATCH is application/merge-patch+json",
                NULL, NULL);
        return false;
    }
    item = body ? cJSON_Parse(body) : NULL;
    if (!cJSON_IsObject(item)) {
        if (item) cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The body is not a PpData", "UNSPECIFIED_MSG_FAILURE", NULL);
        return false;
    }
    if (!udm_mbs_group_af_is_allowed(config, af_instance_id)) {
        cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The AF is not allowed to perform this operation", "AF_NOT_ALLOWED",
                NULL);
        return false;
    }
    cJSON_ArrayForEach(member, item) {
        count++;
        if (strcmp(member->string, MBS_ASSISTANCE_INFO) != 0 && strcmp(member->string, MBS_AUTHORIZATION_INFO) != 0) {
            param = ogs_msprintf("/%s", member->string);
            cJSON_Delete(item);
            answer_error(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The UDM does not modify this attribute of PpData",
                    "MODIFICATION_NOT_ALLOWED", param);
            ogs_free(param);
            return false;
        }
    }
    if (count == 0) {
        cJSON_Delete(item);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The request modifies nothing", "MANDATORY_IE_MISSING", NULL);
        return false;
    }

    if (udm_mbs_group_ext_group_id_is_valid(ue_id))
        plan->group_id = ogs_strdup(ue_id);
    else
        plan->ue_id = ogs_strdup(ue_id);

    if (!read_attribute(item, MBS_ASSISTANCE_INFO, &plan->has_assist, &plan->assist_json, answer, check_assist, plan) ||
            !read_attribute(item, MBS_AUTHORIZATION_INFO, &plan->has_auth, &plan->auth_json, answer, check_auth_value, plan)) {
        cJSON_Delete(item);
        udm_pp_data_plan_clear(plan);
        return false;
    }
    cJSON_Delete(item);
    return true;
}

/* ---------------------------------------------------------------- the steps */

/* The JSON Patch of one attribute: add it (replaces the one that there is) or remove it */
static char *build_patch(const char *name, const char *value_json)
{
    cJSON *patch = cJSON_CreateArray(), *op = cJSON_CreateObject(), *value;
    char *path = ogs_msprintf("/%s", name), *json;

    ogs_assert(patch && op && path);
    cJSON_AddStringToObject(op, "op", value_json ? "add" : "remove");
    cJSON_AddStringToObject(op, "path", path);
    ogs_free(path);
    if (value_json) {
        value = cJSON_Parse(value_json);
        ogs_assert(value);
        cJSON_AddItemToObject(op, "value", value);
    }
    cJSON_AddItemToArray(patch, op);
    json = cJSON_PrintUnformatted(patch);
    cJSON_Delete(patch);
    return json;
}

static void add_item(udm_pp_data_plan_t *plan, const char *ue_id, const char *name, const char *value_json)
{
    udm_pp_data_item_t *item;

    plan->items = ogs_realloc(plan->items, (plan->num_of_items + 1) * sizeof(*plan->items));
    ogs_assert(plan->items);
    item = &plan->items[plan->num_of_items++];
    item->ue_id = ogs_strdup(ue_id);
    item->patch = build_patch(name, value_json);
    item->is_remove = value_json == NULL;
}

/*
 * The requests to the UDR. A single UE: its pp-data. A group: the assistance goes to the UEs of its list, or to every member when
 * there is none (all the UEs of the group are eligible); the authorization goes to every member (a group of UEs, TS 23.247
 * clause 7.2.9, Table 7.2.9-1).
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.6.2.27.
 */
static void make_items(udm_pp_data_plan_t *plan, const cJSON *members)
{
    const cJSON *member;
    int i;

    if (plan->has_assist) {
        if (plan->ue_id)
            add_item(plan, plan->ue_id, MBS_ASSISTANCE_INFO, plan->assist_json);
        else if (plan->num_of_assist_list > 0)
            for (i = 0; i < plan->num_of_assist_list; i++)
                add_item(plan, plan->assist_list[i], MBS_ASSISTANCE_INFO, plan->assist_json);
        else
            cJSON_ArrayForEach(member, members)
                add_item(plan, member->valuestring, MBS_ASSISTANCE_INFO, plan->assist_json);
    }
    if (plan->has_auth) {
        if (plan->ue_id)
            add_item(plan, plan->ue_id, MBS_AUTHORIZATION_INFO, plan->auth_json);
        else
            cJSON_ArrayForEach(member, members)
                add_item(plan, member->valuestring, MBS_AUTHORIZATION_INFO, plan->auth_json);
    }
}

const char *udm_pp_data_item_ue_id(const udm_pp_data_plan_t *plan)
{
    return plan && plan->next < plan->num_of_items ? plan->items[plan->next].ue_id : NULL;
}

const char *udm_pp_data_item_patch(const udm_pp_data_plan_t *plan)
{
    return plan && plan->next < plan->num_of_items ? plan->items[plan->next].patch : NULL;
}

/* The next request to the UDR, or the answer when every item is done */
static udm_pp_data_action_e next_or_done(udm_pp_data_plan_t *plan, udm_mbs_group_answer_t *answer)
{
    if (plan->next < plan->num_of_items)
        return UDM_PP_DATA_UPDATE;
    /* Upon success, an empty response body shall be returned (clause 6.5.3.2.3.1) */
    answer_status(answer, OGS_SBI_HTTP_STATUS_NO_CONTENT);
    return UDM_PP_DATA_ANSWER;
}

udm_pp_data_action_e udm_pp_data_first(udm_pp_data_plan_t *plan, udm_mbs_group_answer_t *answer)
{
    ogs_assert(plan && answer);
    /*
     * A group is read first: it shall have been selected before mbsAssistanceInfo is provisioned with its external group id.
     * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.6.2.2, NOTE 3.
     */
    if (plan->group_id) return UDM_PP_DATA_READ_GROUP;
    make_items(plan, NULL);
    return next_or_done(plan, answer);
}

/*
 * The members of the group that the UDR gave: the UEs that the update is for when it has no list of them. An unknown group is a
 * user that is not found.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.6.2.27.
 */
udm_pp_data_action_e udm_pp_data_group_read(udm_pp_data_plan_t *plan, int nudr_status, const char *nudr_content,
        udm_mbs_group_answer_t *answer)
{
    cJSON *group, *members, *member;

    ogs_assert(plan && answer);
    if (nudr_status == OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "The external group does not exist", "USER_NOT_FOUND", NULL);
        return UDM_PP_DATA_ANSWER;
    }
    group = nudr_status == OGS_SBI_HTTP_STATUS_OK && nudr_content ? cJSON_Parse(nudr_content) : NULL;
    members = group ? cJSON_GetObjectItemCaseSensitive(group, "multicastGroupMemb") : NULL;
    if (!cJSON_IsArray(members)) {
        if (group) cJSON_Delete(group);
        answer_error(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "The UDR gave no 5G MBS Group", "SYSTEM_FAILURE", NULL);
        return UDM_PP_DATA_ANSWER;
    }
    cJSON_ArrayForEach(member, members) {
        if (!cJSON_IsString(member) || !id_is_safe(member->valuestring)) {
            cJSON_Delete(group);
            answer_error(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "A member of the group is not a GPSI",
                    "SYSTEM_FAILURE", NULL);
            return UDM_PP_DATA_ANSWER;
        }
    }
    make_items(plan, members);
    cJSON_Delete(group);
    return next_or_done(plan, answer);
}

/*
 * The response of the UDR to the PATCH of the pp-data of one UE. A UE that is not known is a user that is not found. The removal
 * of what is not there has nothing to do: the UDR says 422 (assumption A-REMOVE). A failure stops the update: the UEs before it
 * keep the change, none is undone (assumption A-PARTIAL).
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.5.3.2.3.1.
 */
udm_pp_data_action_e udm_pp_data_updated(udm_pp_data_plan_t *plan, int nudr_status, const char *nudr_content,
        udm_mbs_group_answer_t *answer)
{
    (void)nudr_content;
    ogs_assert(plan && answer && plan->next < plan->num_of_items);

    if (nudr_status == OGS_SBI_HTTP_STATUS_NO_CONTENT ||
            (plan->items[plan->next].is_remove && nudr_status == 422)) {
        plan->next++;
        return next_or_done(plan, answer);
    }
    if (nudr_status == OGS_SBI_HTTP_STATUS_NOT_FOUND)
        answer_error(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "The UE does not exist", "USER_NOT_FOUND", NULL);
    else if (nudr_status == OGS_SBI_HTTP_STATUS_FORBIDDEN)
        answer_error(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The modification is not allowed", "MODIFICATION_NOT_ALLOWED", NULL);
    else
        answer_error(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "The UDR cannot serve the request", "SYSTEM_FAILURE", NULL);
    return UDM_PP_DATA_ANSWER;
}
