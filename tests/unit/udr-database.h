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
 * The database of the UDR in a unit test: a map of collections in memory, with the queries and the updates that the UDR uses. The
 * executable is linked with --wrap of the ogs_dbi_document_...() functions. To be included after sbi-peer.h.
 */
#ifndef TEST_UNIT_UDR_DATABASE_H
#define TEST_UNIT_UDR_DATABASE_H

static cJSON *database;
static bool database_down;

static bool same_or_in(const cJSON *value, const cJSON *condition)
{
    const cJSON *in = cJSON_GetObjectItemCaseSensitive(condition, "$in"), *item = NULL;

    if (cJSON_IsArray(value)) {
        cJSON_ArrayForEach(item, value)
            if (same_or_in(item, condition))
                return true;
        return false;
    }
    if (!in)
        return value && cJSON_Compare(value, condition, 1);
    cJSON_ArrayForEach(item, in)
        if (value && cJSON_Compare(value, item, 1))
            return true;
    return false;
}

static cJSON *next_match(const char *collection, const cJSON *query, const cJSON *previous)
{
    cJSON *document = previous ? previous->next : NULL;
    const cJSON *condition = NULL;

    if (!previous && cJSON_GetObjectItemCaseSensitive(database, collection))
        document = cJSON_GetObjectItemCaseSensitive(database, collection)->child;
    for (; document; document = document->next) {
        bool match = true;

        cJSON_ArrayForEach(condition, query)
            match = match && same_or_in(at(document, condition->string), condition);
        if (match)
            return document;
    }
    return NULL;
}

char *__wrap_ogs_dbi_document_find(const char *collection, const char *query_text);
char *__wrap_ogs_dbi_document_find(const char *collection, const char *query_text)
{
    cJSON *query = cJSON_Parse(query_text), *result = cJSON_CreateArray(), *document = NULL;
    char *text, *copy;

    ogs_assert(cJSON_IsObject(query));
    while ((document = next_match(collection, query, document)))
        cJSON_AddItemToArray(result, cJSON_Duplicate(document, 1));
    text = cJSON_PrintUnformatted(result);
    copy = database_down ? NULL : ogs_strdup(text);
    cJSON_free(text);
    cJSON_Delete(query);
    cJSON_Delete(result);
    return copy;
}

ogs_dbi_result_e __wrap_ogs_dbi_document_insert(const char *collection, const char *text);
ogs_dbi_result_e __wrap_ogs_dbi_document_insert(const char *collection, const char *text)
{
    cJSON *document = cJSON_Parse(text), *query = cJSON_CreateObject();
    bool exists;

    ogs_assert(document);
    cJSON_AddItemToObject(query, "_id", cJSON_Duplicate(at(document, "_id"), 1));
    exists = next_match(collection, query, NULL) != NULL;
    cJSON_Delete(query);
    if (exists || database_down) {
        cJSON_Delete(document);
        return database_down ? OGS_DBI_FAILED : OGS_DBI_EXISTS;
    }
    if (!at(database, collection))
        cJSON_AddArrayToObject(database, collection);
    cJSON_AddItemToArray(at(database, collection), document);
    return OGS_DBI_DONE;
}

ogs_dbi_result_e __wrap_ogs_dbi_document_update(const char *collection, const char *query_text, const char *text);
ogs_dbi_result_e __wrap_ogs_dbi_document_update(const char *collection, const char *query_text, const char *text)
{
    cJSON *query = cJSON_Parse(query_text), *update = cJSON_Parse(text), *document;
    const cJSON *member = NULL;

    ogs_assert(query && at(update, "$set"));
    document = next_match(collection, query, NULL);
    if (document && !database_down)
        cJSON_ArrayForEach(member, at(update, "$set"))
            ogs_sbi_json_set(document, member->string, cJSON_Duplicate(member, 1));
    cJSON_Delete(query);
    cJSON_Delete(update);
    return database_down ? OGS_DBI_FAILED : document ? OGS_DBI_DONE : OGS_DBI_NOT_FOUND;
}

ogs_dbi_result_e __wrap_ogs_dbi_document_delete(const char *collection, const char *query_text);
ogs_dbi_result_e __wrap_ogs_dbi_document_delete(const char *collection, const char *query_text)
{
    cJSON *query = cJSON_Parse(query_text), *document = next_match(collection, query, NULL);

    cJSON_Delete(query);
    if (database_down || !document)
        return database_down ? OGS_DBI_FAILED : OGS_DBI_NOT_FOUND;
    cJSON_Delete(cJSON_DetachItemViaPointer(at(database, collection), document));
    return OGS_DBI_DONE;
}

static void database_set(const char *text)
{
    cJSON_Delete(database);
    database = cJSON_Parse(text);
    ogs_assert(database);
}

#endif /* TEST_UNIT_UDR_DATABASE_H */
