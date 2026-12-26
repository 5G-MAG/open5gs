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

static bson_t *bson_from_text(const char *text)
{
    bson_error_t error;
    bson_t *bson;

    ogs_assert(text);
    bson = bson_new_from_json((const uint8_t *)text, -1, &error);
    if (!bson)
        ogs_error("bson_new_from_json() failure: %s", error.message);
    return bson;
}

static mongoc_collection_t *collection_get(const char *name)
{
    ogs_assert(name);
    if (!ogs_mongoc()->client || !ogs_mongoc()->name) {
        ogs_error("There is no database");
        return NULL;
    }
    return mongoc_client_get_collection(ogs_mongoc()->client, ogs_mongoc()->name, name);
}

char *ogs_dbi_document_find(const char *collection_name, const char *query_text)
{
    mongoc_collection_t *collection = collection_get(collection_name);
    bson_t *query = bson_from_text(query_text);
    mongoc_cursor_t *cursor = NULL;
    const bson_t *document;
    bson_error_t error;
    char *documents = NULL;

    if (!collection || !query)
        goto out;

    cursor = mongoc_collection_find_with_opts(collection, query, NULL, NULL);
    ogs_assert(cursor);
    documents = ogs_strdup("[");
    ogs_assert(documents);
    while (mongoc_cursor_next(cursor, &document)) {
        char *text = bson_as_relaxed_extended_json(document, NULL);

        ogs_assert(text);
        documents = ogs_mstrcatf(documents, "%s%s", documents[1] ? "," : "", text);
        ogs_assert(documents);
        bson_free(text);
    }
    if (mongoc_cursor_error(cursor, &error)) {
        ogs_error("Cursor Failure: %s", error.message);
        ogs_free(documents);
        documents = NULL;
    } else {
        documents = ogs_mstrcatf(documents, "]");
        ogs_assert(documents);
    }

out:
    if (cursor)
        mongoc_cursor_destroy(cursor);
    if (query)
        bson_destroy(query);
    if (collection)
        mongoc_collection_destroy(collection);
    return documents;
}

ogs_dbi_result_e ogs_dbi_document_insert(const char *collection_name, const char *document_text)
{
    mongoc_collection_t *collection = collection_get(collection_name);
    bson_t *document = bson_from_text(document_text);
    bson_error_t error;
    ogs_dbi_result_e result = OGS_DBI_FAILED;

    if (collection && document) {
        if (mongoc_collection_insert_one(collection, document, NULL, NULL, &error))
            result = OGS_DBI_DONE;
        else if (error.code == MONGOC_ERROR_DUPLICATE_KEY)
            result = OGS_DBI_EXISTS;
        else
            ogs_error("mongoc_collection_insert_one() failure: %s", error.message);
    }
    if (document)
        bson_destroy(document);
    if (collection)
        mongoc_collection_destroy(collection);
    return result;
}

/* An update if there is one, a deletion otherwise; counter is the member of the reply that tells how many documents the query gave */
static ogs_dbi_result_e document_change(const char *collection_name, const char *query_text, const char *update_text, const char *counter)
{
    mongoc_collection_t *collection = collection_get(collection_name);
    bson_t *query = bson_from_text(query_text), *update = update_text ? bson_from_text(update_text) : NULL, reply;
    bson_error_t error;
    bson_iter_t iter;
    ogs_dbi_result_e result = OGS_DBI_FAILED;

    if (collection && query && (update || !update_text)) {
        bool done = update ? mongoc_collection_update_one(collection, query, update, NULL, &reply, &error) :
            mongoc_collection_delete_one(collection, query, NULL, &reply, &error);

        if (!done)
            ogs_error("Cannot change a document of %s: %s", collection_name, error.message);
        else if (bson_iter_init_find(&iter, &reply, counter) && bson_iter_as_int64(&iter) > 0)
            result = OGS_DBI_DONE;
        else
            result = OGS_DBI_NOT_FOUND;
        bson_destroy(&reply);
    }
    if (update)
        bson_destroy(update);
    if (query)
        bson_destroy(query);
    if (collection)
        mongoc_collection_destroy(collection);
    return result;
}

ogs_dbi_result_e ogs_dbi_document_update(const char *collection, const char *query, const char *update)
{
    ogs_assert(update);
    return document_change(collection, query, update, "matchedCount");
}

ogs_dbi_result_e ogs_dbi_document_delete(const char *collection, const char *query)
{
    return document_change(collection, query, NULL, "deletedCount");
}
