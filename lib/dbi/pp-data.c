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

/* The filter of the subscriber document of a UE; NULL for an identifier that is neither a SUPI nor a GPSI of this database */
static bson_t *ue_filter(const char *ue_id)
{
    if (!strncmp(ue_id, "imsi-", 5) && ue_id[5]) return BCON_NEW("imsi", BCON_UTF8(ue_id + 5));
    /* msisdn is an array of the subscriber document: a filter on a value matches an element */
    if (!strncmp(ue_id, "msisdn-", 7) && ue_id[7]) return BCON_NEW("msisdn", BCON_UTF8(ue_id + 7));
    return NULL;
}

int ogs_dbi_pp_data_read(const char *ue_id, char **json)
{
    mongoc_cursor_t *cursor;
    bson_t *query, *opts;
    bson_error_t error;
    const bson_t *document;
    bson_iter_t iter;
    int rv = OGS_DONE;

    ogs_assert(ue_id && json);
    *json = NULL;
    if (!ogs_mongoc()->collection.subscriber) return OGS_ERROR;
    query = ue_filter(ue_id);
    if (!query) return OGS_DONE;
    opts = BCON_NEW("projection", "{", "pp_data", BCON_INT32(1), "}");
    cursor = mongoc_collection_find_with_opts(ogs_mongoc()->collection.subscriber, query, opts, NULL);
    if (mongoc_cursor_next(cursor, &document)) {
        rv = OGS_OK;
        if (bson_iter_init_find(&iter, document, "pp_data") && BSON_ITER_HOLDS_DOCUMENT(&iter)) {
            const uint8_t *data = NULL;
            uint32_t length = 0;
            bson_t doc;
            char *text;

            bson_iter_document(&iter, &length, &data);
            if (bson_init_static(&doc, data, length) && (text = bson_as_relaxed_extended_json(&doc, NULL))) {
                *json = ogs_strdup(text);
                bson_free(text);
            } else {
                ogs_error("[%s] Cannot read pp_data", ue_id);
                rv = OGS_ERROR;
            }
        }
    }
    if (mongoc_cursor_error(cursor, &error)) {
        ogs_error("Cursor Failure: %s", error.message);
        rv = OGS_ERROR;
    }
    mongoc_cursor_destroy(cursor);
    bson_destroy(opts);
    bson_destroy(query);
    return rv;
}

int ogs_dbi_pp_data_write(const char *ue_id, const char *json)
{
    bson_t *query, *update, *doc = NULL, reply;
    bson_error_t error;
    bson_iter_t iter;
    int rv = OGS_OK;

    ogs_assert(ue_id);
    if (!ogs_mongoc()->collection.subscriber) return OGS_ERROR;
    query = ue_filter(ue_id);
    if (!query) return OGS_DONE;
    if (json) {
        doc = bson_new_from_json((const uint8_t *)json, -1, &error);
        if (!doc) {
            ogs_error("The PpData of [%s] is not JSON: %s", ue_id, error.message);
            bson_destroy(query);
            return OGS_ERROR;
        }
        update = BCON_NEW("$set", "{", "pp_data", BCON_DOCUMENT(doc), "}");
    } else {
        update = BCON_NEW("$unset", "{", "pp_data", BCON_UTF8(""), "}");
    }

    if (!mongoc_collection_update_one(ogs_mongoc()->collection.subscriber, query, update, NULL, &reply, &error)) {
        ogs_error("mongoc_collection_update_one() failure: %s", error.message);
        rv = OGS_ERROR;
    } else if (bson_iter_init_find(&iter, &reply, "matchedCount") && BSON_ITER_HOLDS_NUMBER(&iter) &&
            bson_iter_as_int64(&iter) == 0) {
        rv = OGS_DONE;
    }
    bson_destroy(&reply);
    bson_destroy(update);
    if (doc) bson_destroy(doc);
    bson_destroy(query);
    return rv;
}
