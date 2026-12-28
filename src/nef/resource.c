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

#include "resource.h"
#include "event.h"

static OGS_POOL(nef_resource_pool, nef_resource_t);
static ogs_list_t nef_resource_list[MAX_NUM_OF_NEF_RESOURCE_TYPE];

static void timer_expired(void *data);
static void free_resource(nef_resource_t *resource);

void nef_resource_init(void)
{
    int i;

    ogs_pool_init(&nef_resource_pool, ogs_app()->pool.sess);
    for (i = 0; i < MAX_NUM_OF_NEF_RESOURCE_TYPE; i++)
        ogs_list_init(&nef_resource_list[i]);
}

/* After nef_txn_final(): no transaction has a resource. */
void nef_resource_final(void)
{
    nef_resource_t *resource = NULL, *next_resource = NULL;
    int i;

    for (i = 0; i < MAX_NUM_OF_NEF_RESOURCE_TYPE; i++)
        ogs_list_for_each_safe(
                &nef_resource_list[i], next_resource, resource)
            nef_resource_remove(resource);

    ogs_pool_final(&nef_resource_pool);
}

void nef_resource_new_ref(char ref[OGS_UUID_FORMATTED_LENGTH + 1])
{
    ogs_uuid_t uuid;

    ogs_uuid_get(&uuid);
    ogs_uuid_format(ref, &uuid);
}

nef_resource_t *nef_resource_add_free(
        nef_resource_type_e type, const char *ref)
{
    nef_resource_t *resource = NULL;

    ogs_pool_id_calloc(&nef_resource_pool, &resource);
    if (!resource) {
        ogs_error("Too many resources [%d]", (int)ogs_app()->pool.sess);
        return NULL;
    }

    resource->type = type;
    resource->ref = ogs_strdup(ref);
    resource->upstream = cJSON_CreateObject();
    ogs_assert(resource->ref && resource->upstream);
    ogs_list_init(&resource->waiting_list);

    ogs_list_add(&nef_resource_list[type], resource);

    return resource;
}

nef_resource_t *nef_resource_add(nef_txn_t *txn, nef_resource_type_e type)
{
    char ref[OGS_UUID_FORMATTED_LENGTH + 1];

    nef_resource_new_ref(ref);
    return nef_resource_add_with_ref(txn, type, ref);
}

nef_resource_t *nef_resource_add_with_ref(
        nef_txn_t *txn, nef_resource_type_e type, const char *ref)
{
    nef_resource_t *resource = NULL;

    ogs_assert(txn);
    ogs_assert(!txn->resource);

    resource = nef_resource_add_free(type, ref);
    if (!resource) return NULL;

    if (txn->client_id)
        resource->client_id = ogs_strdup(txn->client_id);
    resource->has_features = txn->has_features;
    resource->features = txn->features;
    resource->is_locked = true;
    txn->resource = resource;

    return resource;
}

void nef_resource_remove(nef_resource_t *resource)
{
    ogs_assert(resource);
    ogs_assert(!resource->is_removed);

    ogs_list_remove(&nef_resource_list[resource->type], resource);
    resource->is_removed = true;

    if (resource->t_expiry) {
        ogs_timer_delete(resource->t_expiry);
        resource->t_expiry = NULL;
    }

    if (!resource->is_locked)
        free_resource(resource);
}

static void free_resource(nef_resource_t *resource)
{
    ogs_free(resource->ref);
    ogs_free(resource->af_id);
    ogs_free(resource->client_id);
    cJSON_Delete(resource->body);
    cJSON_Delete(resource->upstream);
    ogs_pool_id_free(&nef_resource_pool, resource);
}

nef_resource_t *nef_resource_find(nef_resource_type_e type, const char *ref)
{
    nef_resource_t *resource = NULL;

    ogs_list_for_each(&nef_resource_list[type], resource)
        if (!strcmp(resource->ref, ref))
            return resource;

    return NULL;
}

nef_resource_t *nef_resource_find_by_id(ogs_pool_id_t id)
{
    nef_resource_t *resource = ogs_pool_find_by_id(&nef_resource_pool, id);

    return resource && !resource->is_removed ? resource : NULL;
}

nef_resource_t *nef_resource_first(nef_resource_type_e type)
{
    return ogs_list_first(&nef_resource_list[type]);
}

nef_resource_t *nef_resource_next(nef_resource_t *resource)
{
    return ogs_list_next(resource);
}

/* === One transaction at a time ============================================ */

void nef_resource_lock(nef_resource_t *resource,
        nef_txn_t *txn, void (*handler)(nef_txn_t *txn))
{
    ogs_assert(resource);
    ogs_assert(txn);
    ogs_assert(!txn->resource);

    if (resource->is_locked) {
        txn->handler = handler;
        ogs_list_add(&resource->waiting_list, &txn->to_waiting_node);
        return;
    }

    resource->is_locked = true;
    txn->resource = resource;
    handler(txn);
}

void nef_resource_unlock(nef_resource_t *resource)
{
    ogs_lnode_t *node = NULL;
    nef_txn_t *txn = NULL;

    ogs_assert(resource);
    ogs_assert(resource->is_locked);

    while (resource->is_removed &&
            (node = ogs_list_first(&resource->waiting_list))) {
        ogs_list_remove(&resource->waiting_list, node);
        txn = ogs_container_of(node, nef_txn_t, to_waiting_node);
        nef_resource_not_found(txn, resource->type);
    }
    if (resource->is_removed) {
        free_resource(resource);
        return;
    }

    resource->is_locked = false;

    node = ogs_list_first(&resource->waiting_list);
    if (node) {
        ogs_list_remove(&resource->waiting_list, node);
        txn = ogs_container_of(node, nef_txn_t, to_waiting_node);
        nef_resource_lock(resource, txn, txn->handler);
    }
}

void nef_resource_abandon(nef_resource_t *resource)
{
    resource->is_locked = false;
    ogs_list_init(&resource->waiting_list);
    if (resource->is_removed)
        free_resource(resource);
}

void nef_resource_start(nef_resource_t *resource,
        void (*handler)(nef_txn_t *txn))
{
    nef_txn_t *txn = nef_txn_add(OGS_INVALID_POOL_ID);

    if (txn)
        nef_resource_lock(resource, txn, handler);
}

/* === Expiry =============================================================== */

void nef_resource_set_expiry(nef_resource_t *resource,
        ogs_time_t time, nef_timer_f expired)
{
    ogs_time_t left;

    ogs_assert(resource);

    if (!time) {
        if (resource->t_expiry)
            ogs_timer_stop(resource->t_expiry);
        return;
    }

    if (!resource->t_expiry) {
        resource->t_expiry = ogs_timer_add(ogs_app()->timer_mgr,
                timer_expired, OGS_UINT_TO_POINTER(resource->id));
        ogs_assert(resource->t_expiry);
    }

    left = time - ogs_time_now();
    resource->expired = expired;
    ogs_timer_start(resource->t_expiry, ogs_max(left, 1));
}

static void timer_expired(void *data)
{
    nef_resource_t *resource =
        nef_resource_find_by_id(OGS_POINTER_TO_UINT(data));

    if (resource)
        nef_event_send_timer(resource->expired, resource->id);
}

const char *nef_resource_upstream(
        const nef_resource_t *resource, const char *name)
{
    return nef_json_string(resource->upstream, name);
}

/*
 * TS 29.522 V19.8.0 table 5.20.7.3-1: “The targeted Individual MBS Session does not exist.”
 */
void nef_resource_not_found(nef_txn_t *txn, nef_resource_type_e type)
{
    nef_txn_fail(txn, OGS_SBI_HTTP_STATUS_NOT_FOUND,
            type == NEF_RESOURCE_MBS_SESSION ?
                "MBS_SESSION_CONTEXT_NOT_FOUND" : NULL,
            "The resource does not exist");
}
