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

#include "ogs-dbi.h"

/* The server error "E11000 duplicate key error" */
#define MBS_GROUP_DUPLICATE_KEY 11000

void ogs_mbs_group_clear(ogs_mbs_group_t *group)
{
    int i;

    if (!group) return;
    if (group->ext_group_id) ogs_free(group->ext_group_id);
    if (group->internal_group_id) ogs_free(group->internal_group_id);
    if (group->af_instance_id) ogs_free(group->af_instance_id);
    for (i = 0; i < group->num_of_gpsi; i++)
        if (group->gpsi[i]) ogs_free(group->gpsi[i]);
    if (group->gpsi) ogs_free(group->gpsi);
    memset(group, 0, sizeof(*group));
}

void ogs_mbs_group_list_clear(ogs_mbs_group_list_t *list)
{
    int i;

    if (!list) return;
    for (i = 0; i < list->num_of_group; i++)
        ogs_mbs_group_clear(&list->group[i]);
    if (list->group) ogs_free(list->group);
    memset(list, 0, sizeof(*list));
}

static mongoc_collection_t *collection(void)
{
    return ogs_mongoc()->collection.mbs_group;
}

static void append_strings(bson_t *parent, const char *name, char *const *values, int num)
{
    bson_t array;
    char key[16];
    int i;

    BSON_APPEND_ARRAY_BEGIN(parent, name, &array);
    for (i = 0; i < num; i++) {
        ogs_snprintf(key, sizeof(key), "%d", i);
        BSON_APPEND_UTF8(&array, key, values[i]);
    }
    bson_append_array_end(parent, &array);
}

static bson_t *group_to_bson(const ogs_mbs_group_t *group)
{
    bson_t *doc = bson_new();

    ogs_assert(doc);
    BSON_APPEND_UTF8(doc, "_id", group->ext_group_id);
    BSON_APPEND_UTF8(doc, "internalGroupId", group->internal_group_id ? group->internal_group_id : "");
    if (group->af_instance_id)
        BSON_APPEND_UTF8(doc, "afInstanceId", group->af_instance_id);
    append_strings(doc, "gpsi", group->gpsi, group->num_of_gpsi);
    return doc;
}

static int group_from_bson(const bson_t *document, ogs_mbs_group_t *group)
{
    bson_iter_t iter, child;

    memset(group, 0, sizeof(*group));
    if (!bson_iter_init(&iter, document)) {
        ogs_error("bson_iter_init failed in this document");
        return OGS_ERROR;
    }
    while (bson_iter_next(&iter)) {
        const char *key = bson_iter_key(&iter);
        uint32_t length = 0;

        if (!strcmp(key, "_id") && BSON_ITER_HOLDS_UTF8(&iter)) {
            group->ext_group_id = ogs_strdup(bson_iter_utf8(&iter, &length));
        } else if (!strcmp(key, "internalGroupId") && BSON_ITER_HOLDS_UTF8(&iter)) {
            group->internal_group_id = ogs_strdup(bson_iter_utf8(&iter, &length));
        } else if (!strcmp(key, "afInstanceId") && BSON_ITER_HOLDS_UTF8(&iter)) {
            group->af_instance_id = ogs_strdup(bson_iter_utf8(&iter, &length));
        } else if (!strcmp(key, "gpsi") && BSON_ITER_HOLDS_ARRAY(&iter) && bson_iter_recurse(&iter, &child)) {
            while (bson_iter_next(&child)) {
                char **grown;

                if (!BSON_ITER_HOLDS_UTF8(&child)) continue;
                grown = ogs_realloc(group->gpsi, (group->num_of_gpsi + 1) * sizeof(char *));
                ogs_assert(grown);
                group->gpsi = grown;
                group->gpsi[group->num_of_gpsi++] = ogs_strdup(bson_iter_utf8(&child, &length));
            }
        }
    }
    if (!group->ext_group_id) {
        ogs_mbs_group_clear(group);
        return OGS_ERROR;
    }
    return OGS_OK;
}

int ogs_dbi_mbs_group_create(const ogs_mbs_group_t *group)
{
    bson_t *doc;
    bson_error_t error;
    bool ok;

    ogs_assert(group && group->ext_group_id);
    if (!collection()) return OGS_ERROR;
    doc = group_to_bson(group);
    ok = mongoc_collection_insert_one(collection(), doc, NULL, NULL, &error);
    bson_destroy(doc);
    if (ok) return OGS_OK;
    if (error.code == MBS_GROUP_DUPLICATE_KEY) return OGS_DONE;
    ogs_error("mongoc_collection_insert_one() failure: %s", error.message);
    return OGS_ERROR;
}

int ogs_dbi_mbs_group_read(const char *ext_group_id, ogs_mbs_group_t *group)
{
    mongoc_cursor_t *cursor;
    bson_t *query;
    bson_error_t error;
    const bson_t *document;
    int rv = OGS_DONE;

    ogs_assert(ext_group_id && group);
    memset(group, 0, sizeof(*group));
    if (!collection()) return OGS_ERROR;
    query = BCON_NEW("_id", BCON_UTF8(ext_group_id));
    cursor = mongoc_collection_find_with_opts(collection(), query, NULL, NULL);
    if (mongoc_cursor_next(cursor, &document)) rv = group_from_bson(document, group);
    if (mongoc_cursor_error(cursor, &error)) {
        ogs_error("Cursor Failure: %s", error.message);
        ogs_mbs_group_clear(group);
        rv = OGS_ERROR;
    }
    mongoc_cursor_destroy(cursor);
    bson_destroy(query);
    return rv;
}

int ogs_dbi_mbs_group_update(const ogs_mbs_group_t *group)
{
    bson_t *selector, *doc, reply;
    bson_error_t error;
    bson_iter_t iter;
    bool ok;
    int rv = OGS_OK;

    ogs_assert(group && group->ext_group_id);
    if (!collection()) return OGS_ERROR;
    selector = BCON_NEW("_id", BCON_UTF8(group->ext_group_id));
    doc = group_to_bson(group);
    ok = mongoc_collection_replace_one(collection(), selector, doc, NULL, &reply, &error);
    if (!ok) {
        ogs_error("mongoc_collection_replace_one() failure: %s", error.message);
        rv = OGS_ERROR;
    } else if (bson_iter_init_find(&iter, &reply, "matchedCount") && BSON_ITER_HOLDS_NUMBER(&iter) &&
            bson_iter_as_int64(&iter) == 0) {
        rv = OGS_DONE;
    }
    bson_destroy(&reply);
    bson_destroy(doc);
    bson_destroy(selector);
    return rv;
}

int ogs_dbi_mbs_group_remove(const char *ext_group_id)
{
    bson_t *selector, reply;
    bson_error_t error;
    bson_iter_t iter;
    bool ok;
    int rv = OGS_OK;

    ogs_assert(ext_group_id);
    if (!collection()) return OGS_ERROR;
    selector = BCON_NEW("_id", BCON_UTF8(ext_group_id));
    ok = mongoc_collection_delete_one(collection(), selector, NULL, &reply, &error);
    if (!ok) {
        ogs_error("mongoc_collection_delete_one() failure: %s", error.message);
        rv = OGS_ERROR;
    } else if (bson_iter_init_find(&iter, &reply, "deletedCount") && BSON_ITER_HOLDS_NUMBER(&iter) &&
            bson_iter_as_int64(&iter) == 0) {
        rv = OGS_DONE;
    }
    bson_destroy(&reply);
    bson_destroy(selector);
    return rv;
}

/* field: {$in: [values]}; on an array field it holds when one element is in the list */
static void append_in(bson_t *filter, const char *field, char *const *values, int num)
{
    bson_t in;

    BSON_APPEND_DOCUMENT_BEGIN(filter, field, &in);
    append_strings(&in, "$in", values, num);
    bson_append_document_end(filter, &in);
}

int ogs_dbi_mbs_group_query(char *const *gpsi, int num_of_gpsi, char *const *internal_group_id, int num_of_internal,
        ogs_mbs_group_list_t *list)
{
    mongoc_cursor_t *cursor;
    bson_t *filter = bson_new();
    bson_error_t error;
    const bson_t *document;
    int rv = OGS_OK;

    ogs_assert(list);
    memset(list, 0, sizeof(*list));
    if (!collection()) {
        bson_destroy(filter);
        return OGS_ERROR;
    }
    if (num_of_gpsi > 0) append_in(filter, "gpsi", gpsi, num_of_gpsi);
    if (num_of_internal > 0) append_in(filter, "internalGroupId", internal_group_id, num_of_internal);
    cursor = mongoc_collection_find_with_opts(collection(), filter, NULL, NULL);
    while (mongoc_cursor_next(cursor, &document)) {
        ogs_mbs_group_t *grown = ogs_realloc(list->group, (list->num_of_group + 1) * sizeof(ogs_mbs_group_t));

        ogs_assert(grown);
        list->group = grown;
        if (group_from_bson(document, &list->group[list->num_of_group]) == OGS_OK) list->num_of_group++;
    }
    if (mongoc_cursor_error(cursor, &error)) {
        ogs_error("Cursor Failure: %s", error.message);
        ogs_mbs_group_list_clear(list);
        rv = OGS_ERROR;
    }
    mongoc_cursor_destroy(cursor);
    bson_destroy(filter);
    return rv;
}
