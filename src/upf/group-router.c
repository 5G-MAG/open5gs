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

#include "context.h"
#include "group-router.h"

/* === The timers and counters of RFC 9776 clause 8 and RFC 3810 clause 9 === */

static ogs_time_t query_interval(const upf_group_router_t *router)
{
    return ogs_time_from_sec(router->config->query_interval);
}

static ogs_time_t query_response_interval(const upf_group_router_t *router)
{
    return ogs_time_from_msec(router->config->query_response_interval);
}

/* The Group Membership Interval has two Query Response Intervals in RFC 9776 clause 8.4, and the Multicast Address Listening
 * Interval one in RFC 3810 clause 9.4 */
static ogs_time_t membership_interval(const upf_group_router_t *router)
{
    return router->config->robustness * query_interval(router) +
        (router->family == AF_INET ? 2 : 1) * query_response_interval(router);
}

static ogs_time_t old_host_present_interval(const upf_group_router_t *router)
{
    return router->config->robustness * query_interval(router) + query_response_interval(router);
}

static ogs_time_t last_member_query_interval(const upf_group_router_t *router)
{
    return ogs_time_from_msec(router->config->last_member_query_interval);
}

/* The Last Member Query Count is the Robustness Variable by default */
static ogs_time_t last_member_query_time(const upf_group_router_t *router)
{
    return router->config->robustness * last_member_query_interval(router);
}

/* === The groups and their sources ===================================== */

upf_group_t *upf_group_router_find(upf_group_router_t *router, const uint8_t *group)
{
    upf_group_t *node = NULL;

    ogs_assert(router);
    ogs_assert(group);

    ogs_list_for_each(&router->group_list, node)
        if (!memcmp(node->addr, group, upf_group_addr_len(router->family)))
            return node;
    return NULL;
}

static upf_group_t *group_add(upf_group_router_t *router, const uint8_t *addr)
{
    upf_group_t *group = NULL;

    if (router->num_of_group >= router->config->max_group) {
        ogs_warn("The UE has the %d multicast groups of a PDU session, another one is not joined", router->num_of_group);
        return NULL;
    }
    group = ogs_calloc(1, sizeof(*group));
    ogs_assert(group);
    group->router = router;
    memcpy(group->addr, addr, upf_group_addr_len(router->family));
    ogs_list_add(&router->group_list, group);
    router->num_of_group++;
    return group;
}

static void group_remove(upf_group_t *group)
{
    upf_group_router_t *router = group->router;

    router->ops->removed(router->data, group);
    ogs_list_remove(&router->group_list, group);
    router->num_of_group--;
    if (group->source)
        ogs_free(group->source);
    ogs_free(group);
}

static upf_group_source_t *source_find(const upf_group_t *group, const uint8_t *addr)
{
    int i;

    for (i = 0; i < group->num_of_source; i++)
        if (!group->source[i].deleted && !memcmp(group->source[i].addr, addr, upf_group_addr_len(group->router->family)))
            return &group->source[i];
    return NULL;
}

static upf_group_source_t *source_add(upf_group_t *group, const uint8_t *addr)
{
    upf_group_source_t *source = NULL;

    if (group->num_of_source >= group->router->config->max_source) {
        ogs_warn("The UE has the %d sources of a multicast group, another one is not added", group->num_of_source);
        return NULL;
    }
    if (!group->source) {
        group->source = ogs_calloc(group->router->config->max_source, sizeof(*group->source));
        ogs_assert(group->source);
    }
    source = &group->source[group->num_of_source++];
    memset(source, 0, sizeof(*source));
    memcpy(source->addr, addr, upf_group_addr_len(group->router->family));
    return source;
}

static void source_delete(upf_group_source_t *source)
{
    source->deleted = true;
    source->expiry = 0;
    source->num_of_query = 0;
}

bool upf_group_wants(const upf_group_t *group, const uint8_t *source)
{
    upf_group_source_t *known = NULL;

    ogs_assert(group);
    ogs_assert(source);

    known = source_find(group, source);
    return known ? known->expiry != 0 : group->exclude;
}

/* The user of the router is told of what changed; what is no longer in use goes */
static void commit(upf_group_t *group)
{
    upf_group_router_t *router = group->router;
    int addr_len = upf_group_addr_len(router->family), num_of_join = 0, num_of_leave = 0, left = 0, i;
    uint8_t *join = NULL, *leave = NULL;
    bool join_any = group->exclude && !group->forwarded_any, leave_any = !group->exclude && group->forwarded_any;

    if (group->num_of_source) {
        join = ogs_malloc(2 * group->num_of_source * addr_len);
        ogs_assert(join);
        leave = join + group->num_of_source * addr_len;
    }
    for (i = 0; i < group->num_of_source; i++) {
        upf_group_source_t *source = &group->source[i];
        bool forwarded = !group->exclude && !source->deleted && source->expiry;

        if (forwarded && !source->forwarded)
            memcpy(join + num_of_join++ * addr_len, source->addr, addr_len);
        else if (!forwarded && source->forwarded)
            memcpy(leave + num_of_leave++ * addr_len, source->addr, addr_len);
        source->forwarded = forwarded;
        if (!source->deleted)
            group->source[left++] = *source;
    }
    group->num_of_source = left;
    group->forwarded_any = group->exclude;

    /* the new ones first: what stays is not interrupted */
    if (join_any || num_of_join)
        router->ops->changed(router->data, group, true, join_any, num_of_join, join);
    if (leave_any || num_of_leave)
        router->ops->changed(router->data, group, false, leave_any, num_of_leave, leave);
    if (join)
        ogs_free(join);

    if (!group->exclude && !group->num_of_source)
        group_remove(group);
}

/* === Queries ========================================================== */

static void send_query(upf_group_router_t *router, const uint8_t *group, bool suppress, int num_of_source, const uint8_t *source)
{
    upf_group_query_t query;

    memset(&query, 0, sizeof(query));
    query.family = router->family;
    query.group = group;
    query.suppress = suppress;
    query.num_of_source = num_of_source;
    query.source = source;
    query.robustness = router->config->robustness;
    query.interval = router->config->query_interval;
    query.max_response = group ? router->config->last_member_query_interval : router->config->query_response_interval;
    router->ops->send_query(router->data, &query);
}

/* RFC 9776 clause 6.6.3.2: one query for the sources whose timer runs longer than the Last Member Query Time, another one for the rest */
static void send_source_queries(upf_group_t *group, bool suppress, ogs_time_t now)
{
    int addr_len = upf_group_addr_len(group->router->family), max = upf_igmp_mld_max_source_of_query(group->router->family), num = 0, i;
    ogs_time_t limit = now + last_member_query_time(group->router);
    uint8_t *source = NULL;

    source = ogs_malloc(max * addr_len);
    ogs_assert(source);
    for (i = 0; i < group->num_of_source; i++) {
        if (!group->source[i].num_of_query || (group->source[i].expiry > limit) != suppress)
            continue;
        group->source[i].num_of_query--;
        memcpy(source + num++ * addr_len, group->source[i].addr, addr_len);
        if (num == max) {
            send_query(group->router, group->addr, suppress, num, source);
            num = 0;
        }
    }
    if (num)
        send_query(group->router, group->addr, suppress, num, source);
    ogs_free(source);
}

/* The queries of the group that are due, and when the next ones are */
static void send_group_queries(upf_group_t *group, ogs_time_t now)
{
    int i;

    if (group->num_of_query) {
        group->num_of_query--;
        send_query(group->router, group->addr, group->expiry > now + last_member_query_time(group->router), 0, NULL);
    }
    send_source_queries(group, true, now);
    send_source_queries(group, false, now);

    group->next_query = group->num_of_query ? now + last_member_query_interval(group->router) : 0;
    for (i = 0; i < group->num_of_source; i++)
        if (group->source[i].num_of_query)
            group->next_query = now + last_member_query_interval(group->router);
}

static void lower(ogs_time_t *expiry, ogs_time_t limit)
{
    if (*expiry > limit)
        *expiry = limit;
}

/* Returns false for a source that is being asked for already */
static bool schedule_source_query(upf_group_t *group, upf_group_source_t *source, ogs_time_t now)
{
    if (source->expiry <= now + last_member_query_time(group->router))
        return false;
    source->num_of_query = group->router->config->robustness;
    source->expiry = now + last_member_query_time(group->router);
    return true;
}

/* === Reports ========================================================== */

/* RFC 9776 clauses 6.4.1 and 6.4.2, tables 8 and 9; RFC 3810 clause 7.4 has the same */
static void handle_record(upf_group_t *group, uint8_t type, int num_of_source, const uint8_t *addr, ogs_time_t now)
{
    upf_group_router_t *router = group->router;
    int addr_len = upf_group_addr_len(router->family), i;
    ogs_time_t interval = now + membership_interval(router), query_time = now + last_member_query_time(router);
    ogs_time_t of_new_source = 0;
    bool to_exclude = type == UPF_GROUP_IS_EX || type == UPF_GROUP_TO_EX, was_exclude = group->exclude, query = false;

    for (i = 0; i < group->num_of_source; i++)
        group->source[i].listed = false;

    /* the timer that a source gets when it was not known in the EXCLUDE mode */
    if (type == UPF_GROUP_IS_EX)
        of_new_source = interval;
    else if (was_exclude)
        of_new_source = group->expiry;

    for (i = 0; i < num_of_source; i++, addr += addr_len) {
        upf_group_source_t *source = source_find(group, addr);

        if (type == UPF_GROUP_BLOCK && !was_exclude && !source)
            continue;
        if (!source) {
            source = source_add(group, addr);
            if (!source)
                break;
            source->expiry = to_exclude && !was_exclude ? 0 : of_new_source;
        }
        source->listed = true;
        if (type == UPF_GROUP_IS_IN || type == UPF_GROUP_TO_IN || type == UPF_GROUP_ALLOW)
            source->expiry = interval;
    }

    for (i = 0; i < group->num_of_source; i++) {
        upf_group_source_t *source = &group->source[i];

        if (to_exclude && !source->listed) {
            source_delete(source);
            continue;
        }
        /* Q(G,A*B), Q(G,A-B), Q(G,A-Y) or Q(G,X-A): of the sources whose timer runs */
        if (source->expiry && (((type == UPF_GROUP_BLOCK || type == UPF_GROUP_TO_EX) && source->listed) ||
                    (type == UPF_GROUP_TO_IN && !source->listed)))
            query |= schedule_source_query(group, source, now);
    }
    if (type == UPF_GROUP_TO_IN && was_exclude && group->expiry > query_time) {
        group->num_of_query = router->config->robustness;
        lower(&group->expiry, query_time);
        query = true;
    }
    if (to_exclude) {
        group->exclude = true;
        group->expiry = interval;
    }
    if (query)
        send_group_queries(group, now);
}

static void receive_record(upf_group_router_t *router, const upf_group_record_t *record, ogs_time_t now)
{
    upf_group_t *group = upf_group_router_find(router, record->group);
    int addr_len = upf_group_addr_len(router->family), num_of_source = record->num_of_source, i;
    const uint8_t *addr = record->source;
    uint8_t type = record->type, *allowed = NULL;
    bool to_exclude = type == UPF_GROUP_IS_EX || type == UPF_GROUP_TO_EX;
    bool to_include = type == UPF_GROUP_IS_IN || type == UPF_GROUP_TO_IN || type == UPF_GROUP_ALLOW;

    /* RFC 9776 clause 7.3.2: with an older host, BLOCK records and the sources of the TO_EX records are ignored */
    if (group && group->old_host_expiry > now) {
        if (type == UPF_GROUP_BLOCK)
            return;
        if (type == UPF_GROUP_TO_EX)
            num_of_source = 0;
    }

    /* [Implementation-defined] Jaime (UPV): the EXCLUDE mode asks for any source, so it is accepted only if any source of the group
     * is allowed; in the INCLUDE mode the sources that are not allowed are left out. TS 29.244 V19.6.0 clause 5.25 accepts or
     * denies groups and does not tell of the filter modes. */
    if (to_exclude && !router->ops->is_allowed(router->data, router->family, record->group, NULL)) {
        ogs_debug("The UE may not join the multicast group");
        return;
    }
    if (to_include && num_of_source) {
        int num = 0;

        allowed = ogs_malloc(num_of_source * addr_len);
        ogs_assert(allowed);
        for (i = 0; i < num_of_source; i++)
            if (router->ops->is_allowed(router->data, router->family, record->group, addr + i * addr_len))
                memcpy(allowed + num++ * addr_len, addr + i * addr_len, addr_len);
        num_of_source = num;
        addr = allowed;
    }

    if (!group && (to_exclude || (to_include && num_of_source)))
        group = group_add(router, record->group);
    if (group) {
        if (record->old_host && type == UPF_GROUP_IS_EX)
            group->old_host_expiry = now + old_host_present_interval(router);
        handle_record(group, type, num_of_source, addr, now);
        commit(group);
    }
    if (allowed)
        ogs_free(allowed);
}

void upf_group_router_receive(upf_group_router_t *router, upf_group_message_t *message, ogs_time_t now)
{
    upf_group_record_t record;

    ogs_assert(router);
    ogs_assert(message);
    ogs_assert(message->family == router->family);

    while (upf_igmp_mld_next(message, &record))
        receive_record(router, &record, now);
}

/* === The router ======================================================= */

static void start_queries(upf_group_router_t *router, ogs_time_t now)
{
    router->next_general_query = now;
    router->num_of_startup_query = router->config->robustness;
}

void upf_group_router_init(upf_group_router_t *router, int family,
        const upf_group_router_config_t *config, const upf_group_router_ops_t *ops, void *data, ogs_time_t now)
{
    ogs_assert(router);
    ogs_assert(config);
    ogs_assert(ops);

    memset(router, 0, sizeof(*router));
    router->family = family;
    router->config = config;
    router->ops = ops;
    router->data = data;
    ogs_list_init(&router->group_list);
    start_queries(router, now);
}

static void group_clear(upf_group_t *group)
{
    int i;

    group->exclude = false;
    for (i = 0; i < group->num_of_source; i++)
        source_delete(&group->source[i]);
    commit(group);
}

void upf_group_router_final(upf_group_router_t *router)
{
    upf_group_t *group = NULL, *next = NULL;

    ogs_assert(router);

    ogs_list_for_each_safe(&router->group_list, next, group)
        group_clear(group);
}

void upf_group_router_policy_changed(upf_group_router_t *router, ogs_time_t now)
{
    upf_group_t *group = NULL, *next = NULL;

    ogs_assert(router);

    ogs_list_for_each_safe(&router->group_list, next, group) {
        int i;

        if (group->exclude && !router->ops->is_allowed(router->data, router->family, group->addr, NULL))
            group->exclude = false;
        for (i = 0; i < group->num_of_source; i++)
            if (!group->exclude && (!group->source[i].expiry ||
                        !router->ops->is_allowed(router->data, router->family, group->addr, group->source[i].addr)))
                source_delete(&group->source[i]);
        commit(group);
    }
    /* [Implementation-defined] Jaime (UPV): what the UE asked for and was denied is not kept. The UE is asked at once, instead of at
     * the next General Query, for what it wants, which it may have now. */
    start_queries(router, now);
}

static void group_expire(upf_group_t *group, ogs_time_t now)
{
    bool to_include = group->exclude && group->expiry <= now;
    int i;

    /* RFC 9776 clause 6.5: the sources whose timer runs are those of the INCLUDE mode */
    if (to_include) {
        group->exclude = false;
        group->num_of_query = 0;
    }
    for (i = 0; i < group->num_of_source; i++) {
        upf_group_source_t *source = &group->source[i];

        if (source->expiry > now)
            continue;
        source->expiry = 0;
        source->num_of_query = 0;
        if (!group->exclude)
            source_delete(source);
    }
}

ogs_time_t upf_group_router_run(upf_group_router_t *router, ogs_time_t now)
{
    upf_group_t *group = NULL, *next = NULL;
    ogs_time_t due = 0;

    ogs_assert(router);

    if (router->next_general_query <= now) {
        ogs_time_t interval = query_interval(router);

        if (router->num_of_startup_query && --router->num_of_startup_query)
            interval /= 4;      /* the Startup Query Interval */
        router->next_general_query = now + interval;
        send_query(router, NULL, false, 0, NULL);
    }
    ogs_list_for_each_safe(&router->group_list, next, group) {
        group_expire(group, now);
        if (group->next_query && group->next_query <= now)
            send_group_queries(group, now);
        commit(group);
    }

    due = router->next_general_query;
    ogs_list_for_each(&router->group_list, group) {
        int i;

        if (group->exclude)
            lower(&due, group->expiry);
        if (group->next_query)
            lower(&due, group->next_query);
        for (i = 0; i < group->num_of_source; i++)
            if (group->source[i].expiry)
                lower(&due, group->source[i].expiry);
    }
    return due;
}
