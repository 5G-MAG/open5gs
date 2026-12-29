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

/*
 * Several provisionings may be of the same group or UE, and the UDM has only one value of each parameter. So the NEF
 * sends for a group or a UE what all its provisionings want together: "wanted", in the resource, while a transaction
 * changes it, or else its body.
 */

#include "mbs-pp.h"
#include "mbs-session.h"

static const cJSON *get(const cJSON *json, const char *name)
{
    return cJSON_GetObjectItemCaseSensitive(json, name);
}

/* What a provisioning wants; a null while it is being deleted */
static const cJSON *wanted(const nef_resource_t *resource)
{
    const cJSON *json = get(resource->upstream, "wanted");

    return json ? json : resource->body;
}

static const cJSON *auth_of(const cJSON *body)
{
    return get(body, "mbsSessAuthData");
}

static const char *group_of(const cJSON *body)
{
    return nef_json_string(auth_of(body), "extGroupId");
}

static bool is_of_group(const cJSON *body, const char *group)
{
    const char *own = group_of(body);

    return own && !strcmp(own, group);
}

static const cJSON *assistance_of(const cJSON *body)
{
    return get(get(body, "mbsSessAssistInfo"), "mbsSessAssistData");
}

/* Whether this UE is kept connected in this MBS session */
static bool has_ue(const cJSON *body, const cJSON *session_id, const char *gpsi)
{
    const cJSON *data = NULL, *item = NULL;

    cJSON_ArrayForEach(data, assistance_of(body)) {
        if (!ogs_sbi_json_is_equal(get(data, "mbsSessionId"), session_id))
            continue;
        cJSON_ArrayForEach(item, get(data, "assistanceInfo"))
            if (!strcmp(item->valuestring, gpsi))
                return true;
    }

    return false;
}

/* === What the UDM must have =============================================== */

/* The members of the group, NULL if no provisioning gives them */
static cJSON *members_of(const nef_resource_t *preferred, const char *group)
{
    const nef_resource_t *resource = preferred;
    const cJSON *gpsis = NULL, *gpsi = NULL;
    nef_resource_t *other = NULL;
    cJSON *members = NULL;

    if (is_of_group(wanted(resource), group))
        gpsis = get(auth_of(wanted(resource)), "gpsisList");
    for (other = nef_resource_first(NEF_RESOURCE_MBS_PP);
            other && !gpsis; other = nef_resource_next(other))
        if (is_of_group(wanted(other), group))
            gpsis = get(auth_of(wanted(other)), "gpsisList");
    if (!gpsis) return NULL;

    members = cJSON_CreateArray();
    ogs_assert(members);
    cJSON_ArrayForEach(gpsi, gpsis)
        cJSON_AddItemToArray(members, cJSON_Duplicate(gpsi, true));

    return members;
}

/* 5MbsAuthorizationInfo of the group, null if it may join no session */
static cJSON *authorization_of(const char *group)
{
    nef_resource_t *resource = NULL;
    cJSON *list = cJSON_CreateArray(), *info = NULL;

    ogs_assert(list);
    for (resource = nef_resource_first(NEF_RESOURCE_MBS_PP); resource;
            resource = nef_resource_next(resource)) {
        const cJSON *item = NULL, *old = NULL;

        if (!is_of_group(wanted(resource), group))
            continue;
        cJSON_ArrayForEach(item, get(get(auth_of(wanted(resource)),
                        "mbsSessionIdList"), "5mbsSessionIds")) {
            cJSON_ArrayForEach(old, list)
                if (ogs_sbi_json_is_equal(old, item))
                    break;
            if (!old)
                cJSON_AddItemToArray(list, cJSON_Duplicate(item, true));
        }
    }

    if (!cJSON_GetArraySize(list)) {
        cJSON_Delete(list);
        return cJSON_CreateNull();
    }
    info = cJSON_CreateObject();
    ogs_assert(info);
    cJSON_AddItemToObject(info, "5mbsSessionIds", list);

    return info;
}

/* Another provisioning, that no transaction deletes, is of the group. */
static nef_resource_t *other_of_group(
        const nef_resource_t *resource, const char *group)
{
    nef_resource_t *other = NULL;

    for (other = nef_resource_first(NEF_RESOURCE_MBS_PP); other;
            other = nef_resource_next(other))
        if (other != resource && is_of_group(wanted(other), group))
            return other;

    return NULL;
}

/* { group: true } of the ones that did not exist before; they go with the last provisioning that is of them. */
static cJSON *groups_created_by(nef_resource_t *resource)
{
    cJSON *groups = cJSON_GetObjectItemCaseSensitive(
            resource->upstream, "created");

    if (!groups)
        groups = cJSON_AddObjectToObject(resource->upstream, "created");
    ogs_assert(groups);

    return groups;
}

static void hand_over_groups(nef_resource_t *resource)
{
    cJSON *group = NULL;

    cJSON_ArrayForEach(group, groups_created_by(resource)) {
        nef_resource_t *other = is_of_group(wanted(resource), group->string) ?
            NULL : other_of_group(resource, group->string);

        if (other)
            nef_json_set(groups_created_by(other),
                    group->string, cJSON_CreateTrue());
    }
}

/* === Steps ================================================================ */

/*
 * The state has "steps", each one a parameter of the UDM that changes: { "members": group }, { "authorization": group },
 * { "noAssistance": GPSI }, { "ue": GPSI, "mbsSessionId": … } or { "noGroup": group }. A step sends what the UDM must
 * have at that time.
 *
 * [Implementation-defined] Jaime (UPV): a UE that is no more kept connected in a session loses its whole
 * MbsAssistanceInfo, and then the sessions in which it still is kept are provisioned again. In TS 29.503 V19.7.0 the
 * attribute has one session, and without its list of UEs it is for all of them, not for none.
 */

static void next_step(nef_txn_t *txn);

static cJSON *add_step(cJSON *steps, const char *name, const char *value)
{
    cJSON *step = cJSON_CreateObject();

    ogs_assert(step);
    cJSON_AddStringToObject(step, name, value);
    cJSON_AddItemToArray(steps, step);

    return step;
}

static bool has_step(const cJSON *steps, const char *name, const char *value)
{
    const cJSON *step = NULL;

    cJSON_ArrayForEach(step, steps)
        if (nef_json_string(step, name) &&
            !strcmp(nef_json_string(step, name), value))
            return true;

    return false;
}

static cJSON *step_of_ue(const char *gpsi, const cJSON *session_id)
{
    cJSON *step = cJSON_CreateObject();

    ogs_assert(step);
    cJSON_AddStringToObject(step, "ue", gpsi);
    cJSON_AddItemToObject(
            step, "mbsSessionId", cJSON_Duplicate(session_id, true));

    return step;
}

static void add_steps_of_ues(cJSON *steps, const cJSON *old, const cJSON *new)
{
    const cJSON *data = NULL, *gpsi = NULL;

    cJSON_ArrayForEach(data, assistance_of(old))
        cJSON_ArrayForEach(gpsi, get(data, "assistanceInfo"))
            if (!has_ue(new, get(data, "mbsSessionId"), gpsi->valuestring) &&
                !has_step(steps, "noAssistance", gpsi->valuestring))
                add_step(steps, "noAssistance", gpsi->valuestring);

    /* a UE that loses something gets the new sessions with the ones it keeps */
    cJSON_ArrayForEach(data, assistance_of(new))
        cJSON_ArrayForEach(gpsi, get(data, "assistanceInfo"))
            if (!has_ue(old, get(data, "mbsSessionId"), gpsi->valuestring) &&
                !has_step(steps, "noAssistance", gpsi->valuestring))
                cJSON_AddItemToArray(steps, step_of_ue(
                            gpsi->valuestring, get(data, "mbsSessionId")));
}

/* From what the resource has to what it wants */
static void start_steps(nef_txn_t *txn, void (*done)(nef_txn_t *txn))
{
    nef_resource_t *resource = txn->resource;
    const cJSON *old = resource->body, *new = wanted(resource);
    const char *old_group = group_of(old), *new_group = group_of(new);
    bool is_same_group =
        old_group && new_group && !strcmp(old_group, new_group);
    cJSON *steps = cJSON_AddArrayToObject(txn->state, "steps");

    ogs_assert(steps);
    if (new_group) {
        const cJSON *members = get(auth_of(new), "gpsisList");

        if (members && !(is_same_group && ogs_sbi_json_is_equal(
                        members, get(auth_of(old), "gpsisList"))))
            add_step(steps, "members", new_group);
        if (!is_same_group || !ogs_sbi_json_is_equal(
                    get(auth_of(old), "mbsSessionIdList"),
                    get(auth_of(new), "mbsSessionIdList")))
            add_step(steps, "authorization", new_group);
    }
    if (old_group && !is_same_group)
        add_step(steps, "authorization", old_group);
    add_steps_of_ues(steps, old, new);
    /* the last one, because it cannot be undone */
    if (old_group && !is_same_group) {
        if (nef_json_is_true(get(resource->upstream, "created"), old_group) &&
            !other_of_group(resource, old_group))
            add_step(steps, "noGroup", old_group);
    }

    txn->handler = done;
    txn->step = 0;
    next_step(txn);
}

/* The request of a step. create: of the group, instead of the update of its members */
static void set_request(const nef_txn_t *txn, const cJSON *step,
        bool create, nef_request_t *request)
{
    const nef_resource_t *resource = txn->resource;
    const char *group = NULL, *gpsi = NULL;
    cJSON *info = NULL, *list = NULL;

    memset(request, 0, sizeof(*request));
    request->service_name = OpenAPI_service_name_nudm_pp;
    request->content_type = OGS_SBI_CONTENT_MERGE_PATCH_TYPE;
    request->method = OGS_SBI_HTTP_METHOD_PATCH;

    group = nef_json_string(step, "noGroup");
    if (group) {
        request->method = OGS_SBI_HTTP_METHOD_DELETE;
        request->component[0] = "mbs-group-membership";
        request->component[1] = group;
        request->param[0].name = "af-id";
        request->param[0].value = resource->af_id;
        return;
    }

    request->body = cJSON_CreateObject();
    ogs_assert(request->body);

    group = nef_json_string(step, "members");
    if (group) {
        if (create) {
            request->method = OGS_SBI_HTTP_METHOD_PUT;
            request->content_type = OGS_SBI_CONTENT_JSON_TYPE;
        }
        request->component[0] = "mbs-group-membership";
        request->component[1] = group;
        cJSON_AddItemToObject(request->body,
                "multicastGroupMemb", members_of(resource, group));
        cJSON_AddStringToObject(
                request->body, "afInstanceId", resource->af_id);
        return;
    }

    request->component[1] = "pp-data";
    request->param[0].name = "af-instance-id";
    request->param[0].value = resource->af_id;
    if (nef_json_string(txn->state, "mtcProvider")) {
        request->param[1].name = "mtc-provider-information";
        request->param[1].value = nef_json_string(txn->state, "mtcProvider");
    }

    group = nef_json_string(step, "authorization");
    if (group) {
        request->component[0] = group;
        cJSON_AddItemToObject(request->body,
                "5mbsAuthorizationInfo", authorization_of(group));
        return;
    }

    gpsi = nef_json_string(step, "noAssistance");
    if (gpsi) {
        request->component[0] = gpsi;
        cJSON_AddNullToObject(request->body, "mbsAssistanceInfo");
        return;
    }

    gpsi = nef_json_string(step, "ue");
    request->component[0] = gpsi;
    info = cJSON_AddObjectToObject(request->body, "mbsAssistanceInfo");
    cJSON_AddItemToObject(info, "mbsSessionId",
            cJSON_Duplicate(get(step, "mbsSessionId"), true));
    list = cJSON_AddArrayToObject(info, "assistanceInfo");
    cJSON_AddItemToArray(list, cJSON_CreateString(gpsi));
}

/* Whether the step only takes something out of the UDM */
static bool is_removal(const cJSON *step)
{
    const char *group = nef_json_string(step, "authorization");
    bool is_empty;
    cJSON *info = NULL;

    if (get(step, "noGroup") || get(step, "noAssistance")) return true;
    if (!group) return false;

    info = authorization_of(group);
    is_empty = cJSON_IsNull(info);
    cJSON_Delete(info);
    return is_empty;
}

static const cJSON *current_step(const nef_txn_t *txn)
{
    return cJSON_GetArrayItem(get(txn->state, "steps"), txn->step);
}

static void step_done(nef_txn_t *txn, nef_answer_t *answer);
static void group_created(nef_txn_t *txn, nef_answer_t *answer);
static void undo(nef_txn_t *txn);
static void undo_step_done(nef_txn_t *txn, nef_answer_t *answer);

static bool is_wanted_by_any(const cJSON *step)
{
    nef_resource_t *resource = NULL;

    for (resource = nef_resource_first(NEF_RESOURCE_MBS_PP); resource;
            resource = nef_resource_next(resource))
        if (has_ue(wanted(resource),
                    get(step, "mbsSessionId"), nef_json_string(step, "ue")))
            return true;

    return false;
}

static void next_step(nef_txn_t *txn)
{
    nef_request_t request;

    /* another transaction may have deleted the provisioning that wanted it */
    while (get(current_step(txn), "ue") && !is_wanted_by_any(current_step(txn)))
        txn->step++;

    if (!current_step(txn)) {
        txn->handler(txn);
        return;
    }

    set_request(txn, current_step(txn), false, &request);
    nef_txn_send(txn, &request,
            get(txn->state, "isUndo") ? undo_step_done : step_done);
}

/* The next steps are the sessions in which the UE still is kept connected. */
static void add_steps_of_kept_sessions(nef_txn_t *txn, const char *gpsi)
{
    cJSON *steps = cJSON_GetObjectItemCaseSensitive(txn->state, "steps");
    nef_resource_t *resource = NULL;
    int position = txn->step + 1;

    for (resource = nef_resource_first(NEF_RESOURCE_MBS_PP); resource;
            resource = nef_resource_next(resource)) {
        const cJSON *data = NULL;

        cJSON_ArrayForEach(data, assistance_of(wanted(resource))) {
            const cJSON *session_id = get(data, "mbsSessionId");
            int i;

            if (!has_ue(wanted(resource), session_id, gpsi)) continue;
            for (i = txn->step + 1; i < position; i++)
                if (ogs_sbi_json_is_equal(session_id, get(cJSON_GetArrayItem(
                                    steps, i), "mbsSessionId")))
                    break;
            if (i == position)
                cJSON_InsertItemInArray(
                        steps, position++, step_of_ue(gpsi, session_id));
        }
    }
}

static void step_succeeded(nef_txn_t *txn)
{
    const cJSON *step = current_step(txn);

    if (get(step, "noGroup"))
        cJSON_DeleteItemFromObjectCaseSensitive(
                groups_created_by(txn->resource),
                nef_json_string(step, "noGroup"));
    if (get(step, "noAssistance"))
        add_steps_of_kept_sessions(txn, nef_json_string(step, "noAssistance"));
    txn->step++;
    next_step(txn);
}

static void step_failed(nef_txn_t *txn, nef_answer_t *answer)
{
    cJSON *problem = NULL;
    int status = nef_failure_from_answer(
            answer, nef_mbs_session_causes, &problem);

    nef_txn_respond_problem(txn, status, problem);
    undo(txn);
}

static void step_done(nef_txn_t *txn, nef_answer_t *answer)
{
    const cJSON *step = current_step(txn);
    nef_request_t request;

    /* the group does not exist yet */
    if (get(step, "members") &&
        answer->status == OGS_SBI_HTTP_STATUS_NOT_FOUND) {
        set_request(txn, step, true, &request);
        nef_txn_send(txn, &request, group_created);
        return;
    }
    /* what is not there is removed */
    if (answer->status == OGS_SBI_HTTP_STATUS_NOT_FOUND && is_removal(step)) {
        txn->step++;
        next_step(txn);
        return;
    }
    /* TS 29.571: PatchResult says what the UDM did not modify */
    if (NEF_IS_SUCCESS(answer->status) &&
        cJSON_GetArraySize(get(answer->json, "report")) > 0)
        answer->status = OGS_SBI_HTTP_STATUS_FORBIDDEN;
    if (!NEF_IS_SUCCESS(answer->status)) {
        step_failed(txn, answer);
        return;
    }

    step_succeeded(txn);
}

static void group_created(nef_txn_t *txn, nef_answer_t *answer)
{
    const char *group = nef_json_string(current_step(txn), "members");

    if (!NEF_IS_SUCCESS(answer->status)) {
        step_failed(txn, answer);
        return;
    }

    nef_json_set(groups_created_by(txn->resource), group, cJSON_CreateTrue());
    cJSON_AddStringToObject(txn->state, "newGroup", group);
    txn->step++;
    next_step(txn);
}

/* === Undoing ============================================================== */

static void undo_ended(nef_txn_t *txn);

/* The UDM gets again what the provisionings had before this transaction, that ends with it; the AF has its answer. */
static void undo(nef_txn_t *txn)
{
    nef_resource_t *resource = txn->resource;
    const char *new_group = nef_json_string(txn->state, "newGroup");
    cJSON *steps = cJSON_CreateArray();
    int i;

    ogs_assert(steps);
    cJSON_DeleteItemFromObjectCaseSensitive(resource->upstream, "wanted");
    if (!resource->body)
        nef_json_set(resource->upstream, "wanted", cJSON_CreateNull());
    hand_over_groups(resource);

    for (i = txn->step - 1; i >= 0; i--) {
        const cJSON *step = cJSON_GetArrayItem(get(txn->state, "steps"), i);
        const char *group = nef_json_string(step, "members");
        const char *gpsi = nef_json_string(step, "ue");
        cJSON *members = NULL;

        if (!gpsi) gpsi = nef_json_string(step, "noAssistance");
        if (gpsi) {
            if (!has_step(steps, "noAssistance", gpsi))
                add_step(steps, "noAssistance", gpsi);
        } else if (!group) {
            cJSON_AddItemToArray(steps, cJSON_Duplicate(step, true));
        } else if (new_group) {
            if (!other_of_group(resource, group))
                add_step(steps, "noGroup", group);
        } else if ((members = members_of(resource, group))) {
            cJSON_Delete(members);
            add_step(steps, "members", group);
        } else {
            ogs_warn("The members that the group had are not known");
        }
    }

    nef_json_set(txn->state, "steps", steps);
    nef_json_set(txn->state, "isUndo", cJSON_CreateTrue());
    txn->handler = undo_ended;
    txn->step = 0;
    next_step(txn);
}

static void undo_step_done(nef_txn_t *txn, nef_answer_t *answer)
{
    if (NEF_IS_SUCCESS(answer->status)) {
        step_succeeded(txn);
        return;
    }

    ogs_warn("The UDM keeps a parameter that is not wanted [%d]",
            answer->status);
    if (!answer->status) {
        /* it is out of reach, also for the other steps */
        txn->handler(txn);
        return;
    }
    txn->step++;
    next_step(txn);
}

static void undo_ended(nef_txn_t *txn)
{
    if (!txn->resource->body)
        nef_resource_remove(txn->resource);
    nef_txn_remove(txn);
}

/* === Operations =========================================================== */

static void created(nef_txn_t *txn);
static void updated(nef_txn_t *txn);
static void deleted(nef_txn_t *txn);

/* False, with the end of the transaction, if there is nothing to provision */
static bool prepare(nef_txn_t *txn, cJSON *body)
{
    const cJSON *provider = NULL;

    if (!OGS_SBI_FEATURES_IS_SET(txn->features, NEF_MBS_SESSION_5MBS2))
        cJSON_DeleteItemFromObjectCaseSensitive(body, "mbsSessAssistInfo");
    if (!OGS_SBI_FEATURES_IS_SET(txn->features, NEF_MBS_SESSION_ENNB1))
        cJSON_DeleteItemFromObjectCaseSensitive(body, "mtcProviderId");
    cJSON_DeleteItemFromObjectCaseSensitive(body, "suppFeat");
    nef_add_features(txn, body);

    if (!auth_of(body) && !get(body, "mbsSessAssistInfo")) {
        nef_txn_fail_param(txn, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "MANDATORY_IE_MISSING", "/mbsSessAuthData",
                "or the assistance information, with its feature, is missing");
        return false;
    }

    provider = get(body, "mtcProviderId");
    if (cJSON_IsString(provider))
        cJSON_AddStringToObject(
                txn->state, "mtcProvider", provider->valuestring);

    return true;
}

void nef_handle_mbs_pp_create(nef_txn_t *txn)
{
    cJSON *body = cJSON_Duplicate(txn->body, true);

    ogs_assert(body);
    if (!prepare(txn, body)) {
        cJSON_Delete(body);
        return;
    }

    if (!nef_resource_add(txn, NEF_RESOURCE_MBS_PP)) {
        cJSON_Delete(body);
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
                "INSUFFICIENT_RESOURCES", NULL);
        return;
    }
    txn->resource->af_id = ogs_strdup(nef_json_string(body, "afId"));
    cJSON_AddItemToObject(txn->resource->upstream, "wanted", body);

    start_steps(txn, created);
}

/* What the resource wanted is what it has */
static void accept_wanted(nef_resource_t *resource)
{
    hand_over_groups(resource);
    cJSON_Delete(resource->body);
    resource->body = cJSON_DetachItemFromObjectCaseSensitive(
            resource->upstream, "wanted");
}

static void created(nef_txn_t *txn)
{
    nef_resource_t *resource = txn->resource;
    char *location = nef_resource_uri(txn->stream_id,
            txn->api->name, "mbs-pp", resource->ref);

    if (nef_txn_respond(txn, OGS_SBI_HTTP_STATUS_CREATED, cJSON_Duplicate(
                    get(resource->upstream, "wanted"), true), location)) {
        accept_wanted(resource);
        nef_txn_remove(txn);
    } else {
        ogs_warn("The AF left before its parameters were provisioned");
        undo(txn);
    }
    ogs_free(location);
}

void nef_handle_mbs_pp_list(nef_txn_t *txn)
{
    nef_respond_collection(txn, NEF_RESOURCE_MBS_PP);
}

static void updated(nef_txn_t *txn)
{
    accept_wanted(txn->resource);
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_OK,
            cJSON_Duplicate(txn->resource->body, true));
}

/* body is taken */
static void update(nef_txn_t *txn, cJSON *body)
{
    if (!prepare(txn, body)) {
        cJSON_Delete(body);
        return;
    }

    cJSON_AddItemToObject(txn->resource->upstream, "wanted", body);
    start_steps(txn, updated);
}

void nef_handle_mbs_pp_replace(nef_txn_t *txn)
{
    if (strcmp(nef_json_string(txn->body, "afId"),
                txn->resource->af_id) != 0) {
        nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_FORBIDDEN, NULL,
                "The resource is of another AF");
        return;
    }

    update(txn, cJSON_Duplicate(txn->body, true));
}

void nef_handle_mbs_pp_modify(nef_txn_t *txn)
{
    static const char *const names[] =
        { "mbsSessAuthData", "mbsSessAssistInfo" };
    cJSON *patch = cJSON_CreateObject(), *body = NULL, *item = NULL;
    nef_schema_error_t error;
    int i;

    ogs_assert(patch);
    for (i = 0; i < OGS_ARRAY_SIZE(names); i++) {
        item = cJSON_DetachItemFromObjectCaseSensitive(txn->body, names[i]);
        if (item)
            cJSON_AddItemToObject(patch, names[i], item);
    }
    body = nef_json_merge(
            cJSON_Duplicate(txn->resource->body, true), patch);
    cJSON_Delete(patch);

    if (!nef_schema_check(&nef_schema_mbs_pp_data, body, &error)) {
        cJSON_Delete(body);
        nef_txn_fail_schema(txn, &error);
        return;
    }
    update(txn, body);
}

void nef_handle_mbs_pp_delete(nef_txn_t *txn)
{
    const cJSON *provider = get(txn->resource->body, "mtcProviderId");

    if (cJSON_IsString(provider))
        cJSON_AddStringToObject(
                txn->state, "mtcProvider", provider->valuestring);
    cJSON_AddItemToObject(
            txn->resource->upstream, "wanted", cJSON_CreateNull());
    start_steps(txn, deleted);
}

static void deleted(nef_txn_t *txn)
{
    hand_over_groups(txn->resource);
    nef_resource_remove(txn->resource);
    nef_txn_finish(txn, OGS_SBI_HTTP_STATUS_NO_CONTENT, NULL);
}
