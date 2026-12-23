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

#include "mbs-group.h"

/* ---------------------------------------------------------------- the group record */

void udr_mbs_group_clear(udr_mbs_group_t *group)
{
    ogs_mbs_group_clear(group);
}

void udr_mbs_group_list_clear(udr_mbs_group_list_t *list)
{
    ogs_mbs_group_list_clear(list);
}

static void group_copy(udr_mbs_group_t *dst, const udr_mbs_group_t *src)
{
    int i;

    memset(dst, 0, sizeof(*dst));
    dst->ext_group_id = src->ext_group_id ? ogs_strdup(src->ext_group_id) : NULL;
    dst->internal_group_id = src->internal_group_id ? ogs_strdup(src->internal_group_id) : NULL;
    dst->af_instance_id = src->af_instance_id ? ogs_strdup(src->af_instance_id) : NULL;
    if (src->num_of_gpsi > 0) {
        dst->gpsi = ogs_calloc(src->num_of_gpsi, sizeof(char *));
        ogs_assert(dst->gpsi);
        for (i = 0; i < src->num_of_gpsi; i++)
            dst->gpsi[i] = ogs_strdup(src->gpsi[i]);
        dst->num_of_gpsi = src->num_of_gpsi;
    }
}

static void list_add(udr_mbs_group_list_t *list, const udr_mbs_group_t *group)
{
    udr_mbs_group_t *grown = ogs_realloc(list->group, (list->num_of_group + 1) * sizeof(udr_mbs_group_t));

    ogs_assert(grown);
    list->group = grown;
    group_copy(&list->group[list->num_of_group], group);
    list->num_of_group++;
}

static bool group_has_gpsi(const udr_mbs_group_t *group, char *const *gpsi, int num_of_gpsi)
{
    int i, j;

    for (i = 0; i < group->num_of_gpsi; i++)
        for (j = 0; j < num_of_gpsi; j++)
            if (strcmp(group->gpsi[i], gpsi[j]) == 0) return true;
    return false;
}

/* ---------------------------------------------------------------- the store in memory */

typedef struct memory_node_s {
    ogs_lnode_t lnode;
    udr_mbs_group_t group;
} memory_node_t;

typedef struct memory_store_s {
    udr_mbs_group_store_t store;
    ogs_list_t list;
} memory_store_t;

static memory_node_t *memory_find(memory_store_t *self, const char *ext_group_id)
{
    memory_node_t *node = NULL;

    ogs_list_for_each(&self->list, node)
        if (strcmp(node->group.ext_group_id, ext_group_id) == 0) return node;
    return NULL;
}

static int memory_create(void *ctx, const udr_mbs_group_t *group)
{
    memory_store_t *self = ctx;
    memory_node_t *node;

    if (memory_find(self, group->ext_group_id)) return UDR_MBS_GROUP_EXISTS;
    node = ogs_calloc(1, sizeof(*node));
    ogs_assert(node);
    group_copy(&node->group, group);
    ogs_list_add(&self->list, node);
    return UDR_MBS_GROUP_OK;
}

static int memory_read(void *ctx, const char *ext_group_id, udr_mbs_group_t *group)
{
    memory_node_t *node = memory_find(ctx, ext_group_id);

    if (!node) return UDR_MBS_GROUP_NOT_FOUND;
    group_copy(group, &node->group);
    return UDR_MBS_GROUP_OK;
}

static int memory_update(void *ctx, const udr_mbs_group_t *group)
{
    memory_node_t *node = memory_find(ctx, group->ext_group_id);

    if (!node) return UDR_MBS_GROUP_NOT_FOUND;
    udr_mbs_group_clear(&node->group);
    group_copy(&node->group, group);
    return UDR_MBS_GROUP_OK;
}

static int memory_remove(void *ctx, const char *ext_group_id)
{
    memory_store_t *self = ctx;
    memory_node_t *node = memory_find(self, ext_group_id);

    if (!node) return UDR_MBS_GROUP_NOT_FOUND;
    ogs_list_remove(&self->list, node);
    udr_mbs_group_clear(&node->group);
    ogs_free(node);
    return UDR_MBS_GROUP_OK;
}

static int memory_query(void *ctx, char *const *gpsi, int num_of_gpsi, char *const *internal_group_id,
        int num_of_internal, udr_mbs_group_list_t *list)
{
    memory_store_t *self = ctx;
    memory_node_t *node = NULL;

    memset(list, 0, sizeof(*list));
    ogs_list_for_each(&self->list, node) {
        bool match = true;

        if (num_of_gpsi > 0 && !group_has_gpsi(&node->group, gpsi, num_of_gpsi)) match = false;
        if (match && num_of_internal > 0) {
            int i;

            match = false;
            for (i = 0; i < num_of_internal; i++)
                if (node->group.internal_group_id && strcmp(node->group.internal_group_id, internal_group_id[i]) == 0)
                    match = true;
        }
        if (match) list_add(list, &node->group);
    }
    return UDR_MBS_GROUP_OK;
}

udr_mbs_group_store_t *udr_mbs_group_store_memory(void)
{
    memory_store_t *self = ogs_calloc(1, sizeof(*self));

    ogs_assert(self);
    self->store.ctx = self;
    self->store.create = memory_create;
    self->store.read = memory_read;
    self->store.update = memory_update;
    self->store.remove = memory_remove;
    self->store.query = memory_query;
    ogs_list_init(&self->list);
    return &self->store;
}

void udr_mbs_group_store_memory_final(udr_mbs_group_store_t *store)
{
    memory_store_t *self;
    memory_node_t *node = NULL, *next = NULL;

    if (!store) return;
    self = store->ctx;
    ogs_list_for_each_safe(&self->list, next, node) {
        ogs_list_remove(&self->list, node);
        udr_mbs_group_clear(&node->group);
        ogs_free(node);
    }
    ogs_free(self);
}

/* ---------------------------------------------------------------- patterns */

/* ExtGroupId, pattern "^extgroupid-[^@]+@[^@]+$" (TS 29.503 clause 6.5.3.5.2) */
bool udr_mbs_group_ext_group_id_is_valid(const char *ext_group_id)
{
    const char *prefix = "extgroupid-", *at;

    if (!ext_group_id || strncmp(ext_group_id, prefix, strlen(prefix)) != 0) return false;
    at = strchr(ext_group_id + strlen(prefix), '@');
    if (!at || at == ext_group_id + strlen(prefix)) return false;       /* [^@]+ before the "@" */
    if (!at[1] || strchr(at + 1, '@')) return false;                    /* [^@]+ after it, and no other "@" */
    return true;
}

static bool is_hex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

/* GroupId, pattern "^[A-Fa-f0-9]{8}-[0-9]{3}-[0-9]{2,3}-([A-Fa-f0-9][A-Fa-f0-9]){1,10}$" (TS 29.571) */
bool udr_mbs_group_internal_group_id_is_valid(const char *id)
{
    size_t i, n;

    if (!id || strlen(id) < 8 + 1 + 3 + 1 + 2 + 1 + 2) return false;
    for (i = 0; i < 8; i++) if (!is_hex(id[i])) return false;
    if (id[8] != '-') return false;
    for (i = 9; i < 12; i++) if (!isdigit((unsigned char)id[i])) return false;
    if (id[12] != '-') return false;
    for (n = 0, i = 13; isdigit((unsigned char)id[i]); i++) n++;
    if (n < 2 || n > 3 || id[i] != '-') return false;
    i++;
    for (n = 0; id[i + n]; n++) if (!is_hex(id[i + n])) return false;
    return n >= 2 && n <= 20 && n % 2 == 0;
}

/* ---------------------------------------------------------------- JSON */

static char *group_to_json(const udr_mbs_group_t *group)
{
    cJSON *item = cJSON_CreateObject(), *members;
    char *json;
    int i;

    ogs_assert(item);
    members = cJSON_AddArrayToObject(item, "multicastGroupMemb");
    ogs_assert(members);
    for (i = 0; i < group->num_of_gpsi; i++)
        cJSON_AddItemToArray(members, cJSON_CreateString(group->gpsi[i]));
    if (group->af_instance_id) cJSON_AddStringToObject(item, "afInstanceId", group->af_instance_id);
    if (group->internal_group_id) cJSON_AddStringToObject(item, "internalGroupIdentifier", group->internal_group_id);
    json = cJSON_PrintUnformatted(item);
    cJSON_Delete(item);
    return json;
}

static cJSON *group_to_cjson(const udr_mbs_group_t *group)
{
    char *json = group_to_json(group);
    cJSON *item = cJSON_Parse(json);

    ogs_free(json);
    return item;
}

/* The members of the group from a MulticastMbsGroupMemb (TS 29.503 clause 6.5.6.2.23); NULL and *why if it is not one */
static bool group_from_cjson(cJSON *item, udr_mbs_group_t *group, const char **why)
{
    cJSON *members, *member, *v;
    int n = 0;

    memset(group, 0, sizeof(*group));
    if (!cJSON_IsObject(item)) { *why = "The body is not a MulticastMbsGroupMemb"; return false; }
    members = cJSON_GetObjectItemCaseSensitive(item, "multicastGroupMemb");
    if (!cJSON_IsArray(members) || cJSON_GetArraySize(members) < 1) {
        *why = "multicastGroupMemb is mandatory and has at least one GPSI";
        return false;
    }
    group->gpsi = ogs_calloc(cJSON_GetArraySize(members), sizeof(char *));
    ogs_assert(group->gpsi);
    cJSON_ArrayForEach(member, members) {
        if (!cJSON_IsString(member) || !member->valuestring || !*member->valuestring) {
            *why = "A multicastGroupMemb member is not a GPSI";
            group->num_of_gpsi = n;
            udr_mbs_group_clear(group);
            return false;
        }
        group->gpsi[n++] = ogs_strdup(member->valuestring);
    }
    group->num_of_gpsi = n;
    v = cJSON_GetObjectItemCaseSensitive(item, "afInstanceId");
    if (v) {
        if (!cJSON_IsString(v) || !v->valuestring) {
            *why = "afInstanceId is not a string";
            udr_mbs_group_clear(group);
            return false;
        }
        group->af_instance_id = ogs_strdup(v->valuestring);
    }
    v = cJSON_GetObjectItemCaseSensitive(item, "internalGroupIdentifier");
    if (v) {
        if (!cJSON_IsString(v) || !udr_mbs_group_internal_group_id_is_valid(v->valuestring)) {
            *why = "internalGroupIdentifier is not a GroupId";
            udr_mbs_group_clear(group);
            return false;
        }
        group->internal_group_id = ogs_strdup(v->valuestring);
    }
    return true;
}

/* ---------------------------------------------------------------- answers */

void udr_mbs_group_answer_clear(udr_mbs_group_answer_t *answer)
{
    if (!answer) return;
    if (answer->invalid_param) ogs_free(answer->invalid_param);
    if (answer->content) ogs_free(answer->content);
    memset(answer, 0, sizeof(*answer));
}

static void answer_error(udr_mbs_group_answer_t *answer, int status, const char *title, const char *cause)
{
    memset(answer, 0, sizeof(*answer));
    answer->status = status;
    answer->title = title;
    answer->cause = cause;
}

static void answer_not_found(udr_mbs_group_answer_t *answer)
{
    answer_error(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "The external group id does not exist", "GROUP_IDENTIFIER_NOT_FOUND");
}

static void answer_store_error(udr_mbs_group_answer_t *answer)
{
    answer_error(answer, OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR, "The 5G MBS Group data cannot be accessed", "SYSTEM_FAILURE");
}

/* ---------------------------------------------------------------- operations */

/*
 * The PUT on the individual resource creates the group; the Internal Group ID, assigned by the UDM, is part of the request and
 * of the answer, and a group that exists is a 403.
 * Basis: 3GPP TS 29.505 V19.6.0, clause 5.2.55.3.1.
 */
void udr_mbs_group_put(udr_mbs_group_store_t *store, const char *ext_group_id, const char *body, udr_mbs_group_answer_t *answer)
{
    udr_mbs_group_t group, other;
    udr_mbs_group_list_t list;
    cJSON *item;
    const char *why = NULL;
    int rv;

    ogs_assert(store && answer);
    if (!udr_mbs_group_ext_group_id_is_valid(ext_group_id)) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid external group id", NULL);
        return;
    }
    item = body ? cJSON_Parse(body) : NULL;
    if (!item || !group_from_cjson(item, &group, &why)) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, why ? why : "The body is not JSON", NULL);
        if (item) cJSON_Delete(item);
        return;
    }
    cJSON_Delete(item);
    if (!group.internal_group_id) {
        udr_mbs_group_clear(&group);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                "internalGroupIdentifier is mandatory in a PUT request on Nudr", NULL);
        return;
    }
    group.ext_group_id = ogs_strdup(ext_group_id);

    /* a group that exists is refused whatever its Internal Group ID */
    memset(&other, 0, sizeof(other));
    rv = store->read(store->ctx, ext_group_id, &other);
    if (rv == UDR_MBS_GROUP_OK) {
        udr_mbs_group_clear(&other);
        udr_mbs_group_clear(&group);
        answer_error(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The 5G MBS group exists", NULL);
        return;
    }

    /*
     * The Internal Group ID is unique: another group that has it is a refusal as well, with the cause that TS 29.504 lists for
     * a 5G VN Group (assumption: the same for a multicast MBS group, no cause is listed for it).
     * Basis: 3GPP TS 29.504 V19.8.0, clause 6.1.6.
     */
    rv = store->query(store->ctx, NULL, 0, &group.internal_group_id, 1, &list);
    if (rv == UDR_MBS_GROUP_OK && list.num_of_group > 0) {
        udr_mbs_group_list_clear(&list);
        udr_mbs_group_clear(&group);
        answer_error(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The internal group id is taken by another group",
                "INTERNAL_GROUP_ID_NOT_UNIQUE");
        return;
    }
    if (rv == UDR_MBS_GROUP_OK) udr_mbs_group_list_clear(&list);
    rv = store->create(store->ctx, &group);
    if (rv == UDR_MBS_GROUP_EXISTS) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The 5G MBS group exists", NULL);
    } else if (rv != UDR_MBS_GROUP_OK) {
        answer_store_error(answer);
    } else {
        memset(answer, 0, sizeof(*answer));
        answer->status = OGS_SBI_HTTP_STATUS_CREATED;
        answer->content = group_to_json(&group);
    }
    udr_mbs_group_clear(&group);
}

void udr_mbs_group_get(udr_mbs_group_store_t *store, const char *ext_group_id, udr_mbs_group_answer_t *answer)
{
    udr_mbs_group_t group;
    int rv;

    ogs_assert(store && answer);
    if (!udr_mbs_group_ext_group_id_is_valid(ext_group_id)) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid external group id", NULL);
        return;
    }
    memset(&group, 0, sizeof(group));
    rv = store->read(store->ctx, ext_group_id, &group);
    if (rv == UDR_MBS_GROUP_NOT_FOUND) {
        answer_not_found(answer);
    } else if (rv != UDR_MBS_GROUP_OK) {
        answer_store_error(answer);
    } else {
        memset(answer, 0, sizeof(*answer));
        answer->status = OGS_SBI_HTTP_STATUS_OK;
        answer->content = group_to_json(&group);
    }
    udr_mbs_group_clear(&group);
}

void udr_mbs_group_delete(udr_mbs_group_store_t *store, const char *ext_group_id, udr_mbs_group_answer_t *answer)
{
    int rv;

    ogs_assert(store && answer);
    if (!udr_mbs_group_ext_group_id_is_valid(ext_group_id)) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid external group id", NULL);
        return;
    }
    rv = store->remove(store->ctx, ext_group_id);
    if (rv == UDR_MBS_GROUP_NOT_FOUND) {
        answer_not_found(answer);
    } else if (rv != UDR_MBS_GROUP_OK) {
        answer_store_error(answer);
    } else {
        memset(answer, 0, sizeof(*answer));
        answer->status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
    }
}

/* The modification that is refused: 403 with the JSON pointer of the attribute that cannot be modified */
static void answer_modification_not_allowed(udr_mbs_group_answer_t *answer, const char *pointer)
{
    answer_error(answer, OGS_SBI_HTTP_STATUS_FORBIDDEN, "The modification is not allowed", "MODIFICATION_NOT_ALLOWED");
    answer->invalid_param = ogs_strdup(pointer ? pointer : "");
}

/* "/multicastGroupMemb/3" -> 3, "/multicastGroupMemb/-" -> -1 (the end); -2: not an index */
static int array_index(const char *text)
{
    char *end = NULL;
    long n;

    if (strcmp(text, "-") == 0) return -1;
    if (!*text || !isdigit((unsigned char)text[0])) return -2;
    n = strtol(text, &end, 10);
    if (*end || n > 100000) return -2;
    return (int)n;
}

/* One JSON Patch operation on the group document; false and *pointer for an operation that is not allowed */
static bool apply_operation(cJSON *doc, const char *op, const char *path, cJSON *value)
{
    static const char *members = "/multicastGroupMemb";
    cJSON *array;
    int index;

    if (!path) return false;
    if (strcmp(op, "add") != 0 && strcmp(op, "replace") != 0 && strcmp(op, "remove") != 0) return false;

    if (strcmp(path, "/afInstanceId") == 0) {
        if (strcmp(op, "remove") == 0) {
            cJSON_DeleteItemFromObjectCaseSensitive(doc, "afInstanceId");
            return true;
        }
        if (!cJSON_IsString(value)) return false;
        if (cJSON_GetObjectItemCaseSensitive(doc, "afInstanceId"))
            cJSON_ReplaceItemInObjectCaseSensitive(doc, "afInstanceId", cJSON_Duplicate(value, 1));
        else
            cJSON_AddItemToObject(doc, "afInstanceId", cJSON_Duplicate(value, 1));
        return true;
    }
    if (strcmp(path, members) == 0) {
        /* the whole list is mandatory: it is replaced, not removed */
        if (strcmp(op, "remove") == 0 || !cJSON_IsArray(value)) return false;
        cJSON_ReplaceItemInObjectCaseSensitive(doc, "multicastGroupMemb", cJSON_Duplicate(value, 1));
        return true;
    }
    if (strncmp(path, members, strlen(members)) == 0 && path[strlen(members)] == '/') {
        array = cJSON_GetObjectItemCaseSensitive(doc, "multicastGroupMemb");
        index = array_index(path + strlen(members) + 1);
        if (!array || index == -2) return false;
        if (strcmp(op, "remove") == 0) {
            if (index < 0 || index >= cJSON_GetArraySize(array)) return false;
            cJSON_DeleteItemFromArray(array, index);
            return true;
        }
        if (!cJSON_IsString(value)) return false;
        if (strcmp(op, "replace") == 0) {
            if (index < 0 || index >= cJSON_GetArraySize(array)) return false;
            cJSON_ReplaceItemInArray(array, index, cJSON_Duplicate(value, 1));
            return true;
        }
        /* add: at the end for "-", else before the member at the index */
        if (index == -1 || index == cJSON_GetArraySize(array)) {
            cJSON_AddItemToArray(array, cJSON_Duplicate(value, 1));
            return true;
        }
        if (index > cJSON_GetArraySize(array)) return false;
        cJSON_InsertItemInArray(array, index, cJSON_Duplicate(value, 1));
        return true;
    }
    return false;
}

/*
 * The PATCH on the individual resource: the instructions are applied to the group as a whole (none if one cannot be), the
 * Internal Group ID cannot be modified, and the group keeps at least one member.
 * Basis: 3GPP TS 29.505 V19.6.0, clause 5.2.55.3.3.
 */
void udr_mbs_group_patch(udr_mbs_group_store_t *store, const char *ext_group_id, const char *body, udr_mbs_group_answer_t *answer)
{
    udr_mbs_group_t group, modified;
    cJSON *patch, *doc, *entry;
    const char *why = NULL;
    int rv;

    ogs_assert(store && answer);
    if (!udr_mbs_group_ext_group_id_is_valid(ext_group_id)) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "Invalid external group id", NULL);
        return;
    }
    patch = body ? cJSON_Parse(body) : NULL;
    if (!cJSON_IsArray(patch) || cJSON_GetArraySize(patch) < 1) {
        if (patch) cJSON_Delete(patch);
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "The body is not an array of PatchItem", NULL);
        return;
    }
    memset(&group, 0, sizeof(group));
    rv = store->read(store->ctx, ext_group_id, &group);
    if (rv == UDR_MBS_GROUP_NOT_FOUND) {
        cJSON_Delete(patch);
        answer_not_found(answer);
        return;
    }
    if (rv != UDR_MBS_GROUP_OK) {
        cJSON_Delete(patch);
        answer_store_error(answer);
        return;
    }
    doc = group_to_cjson(&group);
    ogs_assert(doc);
    cJSON_ArrayForEach(entry, patch) {
        cJSON *op = cJSON_GetObjectItemCaseSensitive(entry, "op");
        cJSON *path = cJSON_GetObjectItemCaseSensitive(entry, "path");
        cJSON *value = cJSON_GetObjectItemCaseSensitive(entry, "value");

        if (!cJSON_IsString(op) || !cJSON_IsString(path)) {
            answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "A PatchItem has no op or no path", NULL);
            goto done;
        }
        if (!apply_operation(doc, op->valuestring, path->valuestring, value)) {
            answer_modification_not_allowed(answer, path->valuestring);
            goto done;
        }
    }
    if (!group_from_cjson(doc, &modified, &why)) {
        answer_modification_not_allowed(answer, "/multicastGroupMemb");
        goto done;
    }
    /* the ids of the group stay as they are */
    modified.ext_group_id = ogs_strdup(group.ext_group_id);
    if (modified.internal_group_id) ogs_free(modified.internal_group_id);
    modified.internal_group_id = ogs_strdup(group.internal_group_id);
    rv = store->update(store->ctx, &modified);
    udr_mbs_group_clear(&modified);
    if (rv == UDR_MBS_GROUP_NOT_FOUND) {
        answer_not_found(answer);
    } else if (rv != UDR_MBS_GROUP_OK) {
        answer_store_error(answer);
    } else {
        memset(answer, 0, sizeof(*answer));
        answer->status = OGS_SBI_HTTP_STATUS_NO_CONTENT;
    }
done:
    cJSON_Delete(doc);
    cJSON_Delete(patch);
    udr_mbs_group_clear(&group);
}

/* A comma separated query value ("style: form, explode: false") into its words */
static char **split_list(const char *text, int *num)
{
    char *copy, *saveptr = NULL, *p, **words = NULL;
    int n = 0;

    *num = 0;
    if (!text || !*text) return NULL;
    copy = ogs_strdup(text);
    ogs_assert(copy);
    for (p = strtok_r(copy, ",", &saveptr); p; p = strtok_r(NULL, ",", &saveptr)) {
        words = ogs_realloc(words, (n + 1) * sizeof(char *));
        ogs_assert(words);
        words[n++] = ogs_strdup(p);
    }
    ogs_free(copy);
    *num = n;
    return words;
}

static void free_list(char **words, int num)
{
    int i;

    for (i = 0; i < num; i++) ogs_free(words[i]);
    if (words) ogs_free(words);
}

/* The map ExtGroupId -> MulticastMbsGroupMemb of the groups in the list */
static char *map_to_json(const udr_mbs_group_list_t *list)
{
    cJSON *map = cJSON_CreateObject();
    char *json;
    int i;

    ogs_assert(map);
    for (i = 0; i < list->num_of_group; i++)
        cJSON_AddItemToObject(map, list->group[i].ext_group_id, group_to_cjson(&list->group[i]));
    json = cJSON_PrintUnformatted(map);
    cJSON_Delete(map);
    return json;
}

void udr_mbs_group_collection_get(udr_mbs_group_store_t *store, const char *gpsis, udr_mbs_group_answer_t *answer)
{
    udr_mbs_group_list_t list;
    char **words;
    int num;

    ogs_assert(store && answer);
    words = split_list(gpsis, &num);
    if (store->query(store->ctx, words, num, NULL, 0, &list) != UDR_MBS_GROUP_OK) {
        free_list(words, num);
        answer_store_error(answer);
        return;
    }
    free_list(words, num);
    memset(answer, 0, sizeof(*answer));
    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->content = map_to_json(&list);
    udr_mbs_group_list_clear(&list);
}

void udr_mbs_group_internal_get(udr_mbs_group_store_t *store, const char *internal_group_ids, udr_mbs_group_answer_t *answer)
{
    udr_mbs_group_list_t list;
    char **words;
    int num, i;

    ogs_assert(store && answer);
    words = split_list(internal_group_ids, &num);
    if (num < 1) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "internal-group-ids is mandatory", NULL);
        return;
    }
    for (i = 0; i < num; i++) {
        if (!udr_mbs_group_internal_group_id_is_valid(words[i])) {
            free_list(words, num);
            answer_error(answer, OGS_SBI_HTTP_STATUS_BAD_REQUEST, "internal-group-ids has a value that is no GroupId", NULL);
            return;
        }
    }
    if (store->query(store->ctx, NULL, 0, words, num, &list) != UDR_MBS_GROUP_OK) {
        free_list(words, num);
        answer_store_error(answer);
        return;
    }
    free_list(words, num);
    memset(answer, 0, sizeof(*answer));
    answer->status = OGS_SBI_HTTP_STATUS_OK;
    answer->content = map_to_json(&list);
    udr_mbs_group_list_clear(&list);
}

/* ---------------------------------------------------------------- the store of the UDR, and the SBI side */

static udr_mbs_group_store_t *current_store = NULL;

udr_mbs_group_store_t *udr_mbs_group_store(void)
{
    if (!current_store) current_store = udr_mbs_group_store_dbi();
    return current_store;
}

void udr_mbs_group_store_set(udr_mbs_group_store_t *store)
{
    current_store = store;
}

/* The ProblemDetails of an error answer, in JSON: status, title and cause, and the JSON pointers of the attributes in invalidParams */
char *udr_mbs_group_problem_json(const ogs_sbi_message_t *message, const udr_mbs_group_answer_t *answer)
{
    OpenAPI_problem_details_t problem;
    OpenAPI_invalid_param_t invalid_param;
    OpenAPI_list_t *invalid_params = NULL;
    cJSON *item;
    char *json;

    ogs_assert(answer);
    memset(&problem, 0, sizeof(problem));
    if (message && message->h.service.name && message->h.api.version)
        problem.type = ogs_msprintf("/%s/%s", message->h.service.name, message->h.api.version);
    problem.is_status = true;
    problem.status = answer->status;
    problem.title = (char *)answer->title;
    problem.cause = (char *)answer->cause;
    if (answer->invalid_param) {
        memset(&invalid_param, 0, sizeof(invalid_param));
        invalid_param.param = answer->invalid_param;
        invalid_params = OpenAPI_list_create();
        ogs_assert(invalid_params);
        OpenAPI_list_add(invalid_params, &invalid_param);
        problem.invalid_params = invalid_params;
    }
    item = OpenAPI_problem_details_convertToJSON(&problem);
    ogs_assert(item);
    json = cJSON_PrintUnformatted(item);
    cJSON_Delete(item);
    if (invalid_params) OpenAPI_list_free(invalid_params);
    if (problem.type) ogs_free(problem.type);
    return json;
}

static void send_answer(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, udr_mbs_group_answer_t *answer)
{
    ogs_sbi_response_t *response = ogs_sbi_response_new();

    ogs_assert(response);
    response->status = answer->status;
    if (answer->status >= 300) {
        response->http.content = udr_mbs_group_problem_json(message, answer);
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_PROBLEM_TYPE);
    } else if (answer->content) {
        response->http.content = answer->content;
        answer->content = NULL;
        ogs_sbi_header_set(response->http.headers, OGS_SBI_CONTENT_TYPE, OGS_SBI_CONTENT_JSON_TYPE);
    }
    if (response->http.content) response->http.content_length = strlen(response->http.content);
    ogs_assert(true == ogs_sbi_server_send_response(stream, response));
}

/*
 * The group data of the Nudr_DataRepository service: .../subscription-data/group-data/mbs-group-membership (the collection),
 * .../{externalGroupId} (one group) and .../internal (the view by Internal Group ID).
 * Basis: 3GPP TS 29.505 V19.6.0, clauses 5.2.54.2, 5.2.55.2 and 5.2.56.2.
 */
void udr_mbs_group_route(udr_mbs_group_store_t *store, const ogs_sbi_message_t *message, const char *gpsis,
        const char *internal_group_ids, const char *body, udr_mbs_group_answer_t *answer)
{
    const char *method = message->h.method;
    const char *id = message->h.resource.component[3];

    ogs_assert(store && message && answer);
    if (!message->h.resource.component[1] || strcmp(message->h.resource.component[1], "group-data") != 0 ||
            message->h.resource.component[4]) {
        answer_error(answer, OGS_SBI_HTTP_STATUS_NOT_FOUND, "Unknown resource", NULL);
    } else if (!id) {
        if (strcmp(method, OGS_SBI_HTTP_METHOD_GET) == 0)
            udr_mbs_group_collection_get(store, gpsis, answer);
        else
            answer_error(answer, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", NULL);
    } else if (strcmp(id, "internal") == 0) {
        if (strcmp(method, OGS_SBI_HTTP_METHOD_GET) == 0)
            udr_mbs_group_internal_get(store, internal_group_ids, answer);
        else
            answer_error(answer, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", NULL);
    } else if (strcmp(id, "pp-profile-data") == 0) {
        /* clause 5.2.57: the profile data of a group is not kept by this UDR */
        answer_error(answer, OGS_SBI_HTTP_STATUS_NOT_IMPLEMENTED, "The profile data of a 5G MBS group is not supported", NULL);
    } else if (strcmp(method, OGS_SBI_HTTP_METHOD_PUT) == 0) {
        udr_mbs_group_put(store, id, body, answer);
    } else if (strcmp(method, OGS_SBI_HTTP_METHOD_PATCH) == 0) {
        udr_mbs_group_patch(store, id, body, answer);
    } else if (strcmp(method, OGS_SBI_HTTP_METHOD_DELETE) == 0) {
        udr_mbs_group_delete(store, id, answer);
    } else if (strcmp(method, OGS_SBI_HTTP_METHOD_GET) == 0) {
        udr_mbs_group_get(store, id, answer);
    } else {
        answer_error(answer, OGS_SBI_HTTP_STATUS_METHOD_NOT_ALLOWED, "Invalid HTTP method", NULL);
    }
}

bool udr_nudr_dr_handle_mbs_group(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request, ogs_sbi_message_t *message)
{
    udr_mbs_group_answer_t answer;
    udr_mbs_group_store_t *store = udr_mbs_group_store();
    const char *gpsis = NULL, *internal_group_ids = NULL;

    ogs_assert(stream && message);
    memset(&answer, 0, sizeof(answer));
    if (!store) {
        answer_store_error(&answer);
    } else {
        if (request) {
            gpsis = ogs_hash_get(request->http.params, "gpsis", OGS_HASH_KEY_STRING);
            internal_group_ids = ogs_hash_get(request->http.params, "internal-group-ids", OGS_HASH_KEY_STRING);
        }
        udr_mbs_group_route(store, message, gpsis, internal_group_ids, request ? request->http.content : NULL, &answer);
    }
    send_answer(stream, message, &answer);
    udr_mbs_group_answer_clear(&answer);
    return true;
}
