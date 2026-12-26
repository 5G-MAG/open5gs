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


/* The JSON documents of the database. It needs a MongoDB server; without it, the test is skipped. */
#include "ogs-dbi.h"

#define DB_URI "mongodb://127.0.0.1/open5gs-unit-dbi?serverSelectionTimeoutMS=500"
#define SKIPPED 77
#define GROUPS OGS_DBI_MBS_GROUPS

static int failures = 0;
static int checks = 0;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* The documents that the query gives are these; the text has the spaces of the database */
static bool finds(const char *query, const char *expected)
{
    char *documents = ogs_dbi_document_find(GROUPS, query);
    bool same = documents && !strcmp(documents, expected);

    if (!same)
        fprintf(stderr, "%s gives %s\n", query, documents ? documents : "nothing");
    if (documents)
        ogs_free(documents);
    return same;
}

static void test_a_document_is_kept_until_it_is_deleted(void)
{
    CHECK(finds("{}", "[]"));
    CHECK(ogs_dbi_document_insert(GROUPS, "{\"_id\":\"a@b\",\"data\":{\"members\":[\"m1\",\"m2\"],\"n\":5}}") == OGS_DBI_DONE);
    CHECK(ogs_dbi_document_insert(GROUPS, "{\"_id\":\"a@b\",\"data\":{}}") == OGS_DBI_EXISTS);
    CHECK(ogs_dbi_document_insert(GROUPS, "{\"_id\":\"c@d\",\"data\":{\"members\":[\"m3\"]}}") == OGS_DBI_DONE);
    CHECK(finds("{\"_id\":\"a@b\"}", "[{ \"_id\" : \"a@b\", \"data\" : { \"members\" : [ \"m1\", \"m2\" ], \"n\" : 5 } }]"));
    CHECK(finds("{\"data.members\":{\"$in\":[\"m3\",\"m9\"]}}", "[{ \"_id\" : \"c@d\", \"data\" : { \"members\" : [ \"m3\" ] } }]"));
    CHECK(finds("{\"_id\":{\"$in\":[\"a@b\",\"c@d\"]},\"data.n\":6}", "[]"));

    CHECK(ogs_dbi_document_update(GROUPS, "{\"_id\":\"a@b\"}", "{\"$set\":{\"data\":{\"n\":6}}}") == OGS_DBI_DONE);
    /* an update that changes nothing is done */
    CHECK(ogs_dbi_document_update(GROUPS, "{\"_id\":\"a@b\"}", "{\"$set\":{\"data\":{\"n\":6}}}") == OGS_DBI_DONE);
    CHECK(ogs_dbi_document_update(GROUPS, "{\"_id\":\"x@y\"}", "{\"$set\":{\"data\":{}}}") == OGS_DBI_NOT_FOUND);
    CHECK(finds("{\"_id\":\"a@b\"}", "[{ \"_id\" : \"a@b\", \"data\" : { \"n\" : 6 } }]"));

    CHECK(ogs_dbi_document_delete(GROUPS, "{\"_id\":\"a@b\"}") == OGS_DBI_DONE);
    CHECK(ogs_dbi_document_delete(GROUPS, "{\"_id\":\"a@b\"}") == OGS_DBI_NOT_FOUND);
    CHECK(ogs_dbi_document_delete(GROUPS, "{\"_id\":\"c@d\"}") == OGS_DBI_DONE);
    CHECK(finds("{}", "[]"));
}

static void test_what_the_database_does_not_take_fails(void)
{
    CHECK(ogs_dbi_document_find(GROUPS, "not JSON") == NULL);
    CHECK(ogs_dbi_document_find(GROUPS, "{\"$none\":1}") == NULL);
    CHECK(ogs_dbi_document_insert(GROUPS, "{") == OGS_DBI_FAILED);
    CHECK(ogs_dbi_document_update(GROUPS, "{}", "{\"$none\":{}}") == OGS_DBI_FAILED);
    CHECK(ogs_dbi_document_delete(GROUPS, "[") == OGS_DBI_FAILED);
}

int main(void)
{
    ogs_core_initialize();
    ogs_log_install_domain(&__ogs_dbi_domain, "dbi", OGS_LOG_FATAL);

    if (ogs_dbi_init(DB_URI) != OGS_OK) {
        printf("dbi-document: skipped, there is no MongoDB server\n");
        return SKIPPED;
    }
    ogs_assert(mongoc_database_drop(ogs_mongoc()->database, NULL));

    test_a_document_is_kept_until_it_is_deleted();
    test_what_the_database_does_not_take_fails();

    printf("dbi-document: %d checks, %d failures\n", checks, failures);
    ogs_dbi_final();
    ogs_core_terminate();
    return failures ? 1 : 0;
}
