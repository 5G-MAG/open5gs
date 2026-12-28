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

#ifndef NEF_RESOURCE_H
#define NEF_RESOURCE_H

#include "txn.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The resources of the northbound APIs, each one with the resources of other NFs that it stands for. */

typedef enum {
    NEF_RESOURCE_NONE = 0,
    NEF_RESOURCE_MBS_SESSION,
    NEF_RESOURCE_MBS_SESSION_SUBSCRIPTION,
    NEF_RESOURCE_MBS_PP,
    NEF_RESOURCE_MBS_USER_SERVICE,
    NEF_RESOURCE_INGEST_SESSION,
    NEF_RESOURCE_INGEST_SUBSCRIPTION,
    NEF_RESOURCE_GROUP_MESSAGE,
    NEF_RESOURCE_IPTV_CONFIGURATION,
    MAX_NUM_OF_NEF_RESOURCE_TYPE,
} nef_resource_type_e;

struct nef_resource_s {
    ogs_lnode_t lnode;
    ogs_pool_id_t id;

    nef_resource_type_e type;
    char *ref;              /* its identity in the URI */
    char *af_id;            /* NULL if the API does not tell it */
    char *client_id;        /* the AF of the access token that created it */

    cJSON *body;            /* what the AF reads */
    bool has_features;
    uint64_t features;      /* negotiated when it was created */

    cJSON *upstream;        /* what the other NFs have for it */

    ogs_timer_t *t_expiry;
    nef_timer_f expired;

    bool is_locked;
    bool is_removed;
    ogs_list_t waiting_list;
};

void nef_resource_init(void);
void nef_resource_final(void);

/*
 * The new resource belongs to the transaction, and nobody can use it until the
 * transaction ends. NULL if there are too many.
 */
nef_resource_t *nef_resource_add(nef_txn_t *txn, nef_resource_type_e type);
/* A new identity, for a resource that is added later or in this function */
void nef_resource_new_ref(char ref[OGS_UUID_FORMATTED_LENGTH + 1]);
/* The same for the identity ref, which no resource has */
nef_resource_t *nef_resource_add_with_ref(
        nef_txn_t *txn, nef_resource_type_e type, const char *ref);
/* One that no transaction uses; NULL if there are too many */
nef_resource_t *nef_resource_add_free(
        nef_resource_type_e type, const char *ref);
/* The transactions that wait for it are told that it does not exist. */
void nef_resource_remove(nef_resource_t *resource);

nef_resource_t *nef_resource_find(nef_resource_type_e type, const char *ref);
nef_resource_t *nef_resource_find_by_id(ogs_pool_id_t id);
nef_resource_t *nef_resource_first(nef_resource_type_e type);
nef_resource_t *nef_resource_next(nef_resource_t *resource);

/*
 * handler is called when no other transaction uses the resource: the
 * operations on a resource are done one after another.
 */
void nef_resource_lock(nef_resource_t *resource,
        nef_txn_t *txn, void (*handler)(nef_txn_t *txn));
void nef_resource_unlock(nef_resource_t *resource);
/* The transaction that uses it goes away without giving it to the next one */
void nef_resource_abandon(nef_resource_t *resource);
/* The same in a transaction that the NEF starts itself */
void nef_resource_start(nef_resource_t *resource,
        void (*handler)(nef_txn_t *txn));

/* The response 404, and the end of the transaction */
void nef_resource_not_found(nef_txn_t *txn, nef_resource_type_e type);

/* expired is called with the id of the resource; never if time is 0 */
void nef_resource_set_expiry(nef_resource_t *resource,
        ogs_time_t time, nef_timer_f expired);

const char *nef_resource_upstream(
        const nef_resource_t *resource, const char *name);

#ifdef __cplusplus
}
#endif

#endif /* NEF_RESOURCE_H */
