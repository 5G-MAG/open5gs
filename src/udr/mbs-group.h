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

#ifndef UDR_MBS_GROUP_H
#define UDR_MBS_GROUP_H

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "ogs-dbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The 5G MBS Group data of the UDR (TS 29.505 clauses 5.2.54 to 5.2.56): a multicast MBS group, identified by its External
 * Group ID, with its members (GPSIs), the AF that originated it and the Internal Group ID that the UDM assigned.
 *
 * Where the groups are kept is behind udr_mbs_group_store_t (assumption A-D7): the "mbs_groups" collection of the database
 * (src/udr/mbs-group-dbi.c, the same pattern as the subscriber data) or, for the unit test and for a UDR without a
 * database, a list in memory (udr_mbs_group_store_memory()). The functions below take their input as arguments and answer
 * with a udr_mbs_group_answer_t, so that they run without a peer; src/udr/nudr-handler.c puts them on the SBI.
 */

/* The record is the one of the database library (lib/dbi/mbs-group.h) */
typedef ogs_mbs_group_t udr_mbs_group_t;
typedef ogs_mbs_group_list_t udr_mbs_group_list_t;

/* The results of a store operation */
#define UDR_MBS_GROUP_OK            0
#define UDR_MBS_GROUP_NOT_FOUND     1
#define UDR_MBS_GROUP_EXISTS        2
#define UDR_MBS_GROUP_ERROR         3

typedef struct udr_mbs_group_store_s {
    void *ctx;
    /* adds the group; UDR_MBS_GROUP_EXISTS when the External Group ID is taken */
    int (*create)(void *ctx, const udr_mbs_group_t *group);
    /* fills group (the caller clears it) */
    int (*read)(void *ctx, const char *ext_group_id, udr_mbs_group_t *group);
    /* replaces the group of the same External Group ID */
    int (*update)(void *ctx, const udr_mbs_group_t *group);
    int (*remove)(void *ctx, const char *ext_group_id);
    /*
     * The groups of which at least one member is in gpsi (when num_of_gpsi > 0), and whose Internal Group ID is one of
     * internal_group_id (when num_of_internal > 0); both empty: all groups
     */
    int (*query)(void *ctx, char *const *gpsi, int num_of_gpsi, char *const *internal_group_id, int num_of_internal,
            udr_mbs_group_list_t *list);
} udr_mbs_group_store_t;

void udr_mbs_group_clear(udr_mbs_group_t *group);
void udr_mbs_group_list_clear(udr_mbs_group_list_t *list);

/* The groups in memory, for the test and for a UDR that has no database; udr_mbs_group_store_memory_final() frees them */
udr_mbs_group_store_t *udr_mbs_group_store_memory(void);
void udr_mbs_group_store_memory_final(udr_mbs_group_store_t *store);
/* The "mbs_groups" collection of the database (src/udr/mbs-group-dbi.c) */
udr_mbs_group_store_t *udr_mbs_group_store_dbi(void);

typedef struct udr_mbs_group_answer_s {
    int status;                         /* HTTP status code of the response */
    const char *title;                  /* the problem title of an error status */
    const char *cause;                  /* the problem cause of an error status, or NULL */
    char *invalid_param;                /* JSON pointers of the attributes not allowed to be modified, blank separated, or NULL */
    char *content;                      /* JSON of a 200 or 201 answer; the caller frees it with udr_mbs_group_answer_clear() */
} udr_mbs_group_answer_t;

void udr_mbs_group_answer_clear(udr_mbs_group_answer_t *answer);

/* The ExtGroupId and GroupId patterns of TS 29.571 and TS 29.503 */
bool udr_mbs_group_ext_group_id_is_valid(const char *ext_group_id);
bool udr_mbs_group_internal_group_id_is_valid(const char *internal_group_id);

/* PUT (clause 5.2.55.3.1): the MulticastMbsGroupMemb in body creates the group; 201 and the group, or 403 when it exists */
void udr_mbs_group_put(udr_mbs_group_store_t *store, const char *ext_group_id, const char *body, udr_mbs_group_answer_t *answer);
/* GET of one group (clause 5.2.55.3.4) */
void udr_mbs_group_get(udr_mbs_group_store_t *store, const char *ext_group_id, udr_mbs_group_answer_t *answer);
/* PATCH (clause 5.2.55.3.3): body is an array of PatchItem (JSON Patch); 204, or 404, 403 */
void udr_mbs_group_patch(udr_mbs_group_store_t *store, const char *ext_group_id, const char *body, udr_mbs_group_answer_t *answer);
/* DELETE (clause 5.2.55.3.2) */
void udr_mbs_group_delete(udr_mbs_group_store_t *store, const char *ext_group_id, udr_mbs_group_answer_t *answer);
/* GET of the collection, the groups of which a GPSI in the comma separated list is a member (clause 5.2.54.3.1); NULL: all */
void udr_mbs_group_collection_get(udr_mbs_group_store_t *store, const char *gpsis, udr_mbs_group_answer_t *answer);
/* GET of the read only view by Internal Group ID, comma separated list (clause 5.2.56.3.1) */
void udr_mbs_group_internal_get(udr_mbs_group_store_t *store, const char *internal_group_ids, udr_mbs_group_answer_t *answer);

/* The store that the UDR uses (the database, unless udr_mbs_group_store_set() gave another one) and the SBI side */
udr_mbs_group_store_t *udr_mbs_group_store(void);
void udr_mbs_group_store_set(udr_mbs_group_store_t *store);

/*
 * The operation that the method and the resource of message ask for (the group-data resources of clauses 5.2.54 to 5.2.57);
 * gpsis and internal_group_ids are the query values as received, body the request body
 */
void udr_mbs_group_route(udr_mbs_group_store_t *store, const ogs_sbi_message_t *message, const char *gpsis,
        const char *internal_group_ids, const char *body, udr_mbs_group_answer_t *answer);
/* The ProblemDetails of an error answer in JSON, to be freed by the caller */
char *udr_mbs_group_problem_json(const ogs_sbi_message_t *message, const udr_mbs_group_answer_t *answer);
bool udr_nudr_dr_handle_mbs_group(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request, ogs_sbi_message_t *message);

#ifdef __cplusplus
}
#endif

#endif /* UDR_MBS_GROUP_H */
