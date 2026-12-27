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

#include "multicastrouter/multicastrouter.h"

#include "gtp-path.h"
#include "pfcp-path.h"
#include "iptv.h"

#define NUM_OF_FAMILY 2     /* IGMP and MLD, by family_index() */

/* The replication tree of a multicast group: the PDU sessions that joined it */
typedef struct channel_s {
    uint8_t         key[1 + OGS_IPV6_LEN];      /* the address family and the group */
    ogs_list_t      member_list;
} channel_t;

/* A PDU session in it */
typedef struct member_s {
    ogs_lnode_t     lnode;
    channel_t       *channel;
    upf_iptv_t      *iptv;
    upf_group_t     *group;
    ogs_pfcp_urr_id_t urr_id;       /* that the last join was reported with, 0: none */
    /* the last source of the data: whether it is delivered, and with which PDR */
    bool            known_source;
    uint8_t         source[OGS_IPV6_LEN];
    ogs_pfcp_pdr_t  *pdr;           /* NULL: not delivered */
} member_t;

/* What the UPF receives from N6: a group, from one source or from any */
typedef struct upstream_s {
    uint8_t         key[2 + 2 * OGS_IPV6_LEN];  /* the address family, whether there is a source, the group and the source */
    int             users;
    bool            joined;
} upstream_t;

struct upf_iptv_s {
    ogs_pool_id_t   sess_id;
    uint64_t        digest;         /* of the rules */
    bool            has[NUM_OF_FAMILY];
    upf_group_router_t router[NUM_OF_FAMILY];
    ogs_timer_t     *timer;
    bool            ending;         /* the PDU session ends: nobody is told of the leaves */
    /* the joins and leaves to report, all of the same URR */
    ogs_pfcp_urr_id_t urr_id;
    int             num_of_join, num_of_leave;
    ogs_pfcp_ip_multicast_flow_t join[OGS_PFCP_MAX_IP_MULTICAST_FLOW], leave[OGS_PFCP_MAX_IP_MULTICAST_FLOW];
};

static ogs_hash_t *channel_hash, *upstream_hash;

static int family_index(int family)
{
    return family == AF_INET6 ? 1 : 0;
}

static upf_iptv_config_t *config(void)
{
    return &upf_self()->iptv;
}

/* === The start and the end ============================================ */

void upf_iptv_init(void)
{
    channel_hash = ogs_hash_make();
    ogs_assert(channel_hash);
    upstream_hash = ogs_hash_make();
    ogs_assert(upstream_hash);

    /* RFC 9776 clause 8 and RFC 3810 clause 9 */
    memset(config(), 0, sizeof(*config()));
    config()->router.robustness = 2;
    config()->router.query_interval = 125;
    config()->router.query_response_interval = 10000;
    config()->router.last_member_query_interval = 1000;
    config()->router.max_group = 32;
    config()->router.max_source = 32;
    ogs_cpystrn(config()->mld_rule, "mld", sizeof(config()->mld_rule));
}

void upf_iptv_final(void)
{
    ogs_assert(!ogs_hash_count(channel_hash));
    ogs_assert(!ogs_hash_count(upstream_hash));
    ogs_hash_destroy(channel_hash);
    ogs_hash_destroy(upstream_hash);
}

static bool read_number(const char *key, const char *value, uint32_t min, uint32_t max, uint32_t *number)
{
    char *end = NULL;
    unsigned long read = 0;

    errno = 0;
    if (value && isdigit((unsigned char)value[0]))
        read = strtoul(value, &end, 10);
    if (!end || *end || errno || read < min || read > max) {
        ogs_error("upf.iptv.%s is '%s': a number from %u to %u is expected", key, value ? value : "", min, max);
        return false;
    }
    *number = read;
    return true;
}

int upf_iptv_parse_config(ogs_yaml_iter_t *parent)
{
    ogs_yaml_iter_t iter;
    uint32_t number = 0;

    ogs_assert(parent);

    ogs_yaml_iter_recurse(parent, &iter);
    while (ogs_yaml_iter_next(&iter)) {
        const char *key = ogs_yaml_iter_key(&iter), *value = NULL;

        ogs_assert(key);
        if (!strcmp(key, "enabled")) {
            config()->enabled = ogs_yaml_iter_bool(&iter);
            continue;
        }
        value = ogs_yaml_iter_value(&iter);
        if (!strcmp(key, "mld_rule")) {
            if (!value || !strlen(value) || strlen(value) >= sizeof(config()->mld_rule)) {
                ogs_error("upf.iptv.mld_rule is not the name of a predefined rule");
                return OGS_ERROR;
            }
            ogs_cpystrn(config()->mld_rule, value, sizeof(config()->mld_rule));
        } else if (!strcmp(key, "robustness")) {
            /* RFC 9776 clause 8.1: it must not be 0 and should not be 1; more than 7 does not fit in a query */
            if (!read_number(key, value, 1, 7, &number))
                return OGS_ERROR;
            config()->router.robustness = number;
        } else if (!strcmp(key, "query_interval")) {
            if (!read_number(key, value, 1, 31744, &config()->router.query_interval))
                return OGS_ERROR;
        } else if (!strcmp(key, "query_response_interval")) {
            if (!read_number(key, value, 100, 3174400, &config()->router.query_response_interval))
                return OGS_ERROR;
        } else if (!strcmp(key, "last_member_query_interval")) {
            if (!read_number(key, value, 100, 3174400, &config()->router.last_member_query_interval))
                return OGS_ERROR;
        } else if (!strcmp(key, "max_groups")) {
            if (!read_number(key, value, 1, 1024, &number))
                return OGS_ERROR;
            config()->router.max_group = number;
        } else if (!strcmp(key, "max_sources")) {
            if (!read_number(key, value, 1, 1024, &number))
                return OGS_ERROR;
            config()->router.max_source = number;
        } else {
            ogs_warn("unknown key `upf.iptv.%s`", key);
        }
    }
    /* RFC 9776 clause 8.3: the seconds of the Query Response Interval must be less than the Query Interval */
    if (config()->router.query_response_interval >= config()->router.query_interval * 1000) {
        ogs_error("upf.iptv.query_response_interval is not shorter than upf.iptv.query_interval");
        return OGS_ERROR;
    }
    return OGS_OK;
}

/* === The rules of the PDU session ===================================== */

static bool is_mld_rule(const char *name, size_t len)
{
    return len == strlen(config()->mld_rule) && !memcmp(name, config()->mld_rule, len);
}

uint16_t upf_iptv_find_unknown_rule(ogs_pfcp_tlv_create_pdr_t *create_pdr)
{
    int i, j;

    ogs_assert(create_pdr);

    if (!config()->enabled)
        return 0;
    for (i = 0; i < OGS_MAX_NUM_OF_PDR && create_pdr[i].presence; i++)
        for (j = 0; j < OGS_PFCP_MAX_PREDEFINED_RULE && create_pdr[i].activate_predefined_rules[j].presence; j++) {
            ogs_tlv_octet_t *name = &create_pdr[i].activate_predefined_rules[j];

            if (!is_mld_rule(name->data, name->len)) {
                ogs_error("PDR[%d] activates the unknown predefined rule [%.*s]", create_pdr[i].pdr_id.u16, (int)name->len, (char *)name->data);
                return create_pdr[i].pdr_id.u16;
            }
        }
    return 0;
}

/* An uplink PDR that controls the joins of IGMP (AF_INET) or MLD */
static bool controls(const ogs_pfcp_pdr_t *pdr, int family)
{
    ogs_pfcp_rule_t *rule = NULL;
    int i;

    if (pdr->src_if != OGS_PFCP_INTERFACE_ACCESS || !pdr->far ||
            !(pdr->far->apply_action & (OGS_PFCP_APPLY_ACTION_IPMA | OGS_PFCP_APPLY_ACTION_IPMD)))
        return false;
    for (i = 0; i < OGS_PFCP_MAX_PREDEFINED_RULE && pdr->predefined_rule[i]; i++)
        if (family == AF_INET6 && is_mld_rule(pdr->predefined_rule[i], strlen(pdr->predefined_rule[i])))
            return true;
    ogs_list_for_each(&pdr->rule_list, rule)
        if (family == AF_INET && rule->ipfw.proto == IPPROTO_IGMP)
            return true;
    return false;
}

static bool has_flow(const ogs_pfcp_pdr_t *pdr, int family, const uint8_t *group, const uint8_t *source)
{
    int i;

    for (i = 0; i < pdr->num_of_ip_multicast; i++)
        if (ogs_pfcp_ip_multicast_flow_match(&pdr->ip_multicast[i], family, group, source))
            return true;
    return false;
}

/* The PDR with the highest precedence that controls the joins of a group. TS 29.244 V19.6.0 clause 5.25: “if no IP Multicast Addressing Info IE is included, the PDR is meant to match any IP multicast group.” */
static ogs_pfcp_pdr_t *uplink_pdr_of(upf_sess_t *sess, int family, const uint8_t *group, const uint8_t *source)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (controls(pdr, family) && (!pdr->num_of_ip_multicast || has_flow(pdr, family, group, source)))
            return pdr;
    return NULL;
}

static bool join_is_accepted(upf_sess_t *sess, int family, const uint8_t *group, const uint8_t *source)
{
    ogs_pfcp_pdr_t *pdr = uplink_pdr_of(sess, family, group, source);

    return pdr && (pdr->far->apply_action & OGS_PFCP_APPLY_ACTION_IPMA);
}

static ogs_pfcp_pdr_t *downlink_pdr_of(upf_sess_t *sess, int family, const uint8_t *group, const uint8_t *source)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (pdr->src_if == OGS_PFCP_INTERFACE_CORE && !pdr->mbs.presence && has_flow(pdr, family, group, source))
            return pdr;
    return NULL;
}

/* That of the default QoS flow: the last one that matches the packets of any flow */
static ogs_pfcp_pdr_t *default_downlink_pdr(upf_sess_t *sess)
{
    ogs_pfcp_pdr_t *pdr = NULL, *found = NULL;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (pdr->src_if == OGS_PFCP_INTERFACE_CORE && !pdr->mbs.presence && !pdr->num_of_ip_multicast && pdr->far &&
                ogs_list_empty(&pdr->rule_list))
            found = pdr;
    return found;
}

static uint64_t add_to_digest(uint64_t digest, const void *data, size_t len)
{
    const uint8_t *octets = data;
    size_t i;

    for (i = 0; i < len; i++)
        digest = (digest ^ octets[i]) * UINT64_C(0x100000001b3);    /* FNV-1a */
    return digest;
}

static uint64_t digest_of_rules(upf_sess_t *sess)
{
    uint64_t digest = UINT64_C(0xcbf29ce484222325);
    ogs_pfcp_pdr_t *pdr = NULL;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr) {
        if (!controls(pdr, AF_INET) && !controls(pdr, AF_INET6))
            continue;
        digest = add_to_digest(digest, &pdr->id, sizeof(pdr->id));
        digest = add_to_digest(digest, &pdr->precedence, sizeof(pdr->precedence));
        digest = add_to_digest(digest, &pdr->far->apply_action, sizeof(pdr->far->apply_action));
        digest = add_to_digest(digest, pdr->ip_multicast, pdr->num_of_ip_multicast * sizeof(*pdr->ip_multicast));
    }
    return digest;
}

/* === N6 =============================================================== */

/* TS 23.316 V19.3.0 clause 7.7.1.1.1: what the UPF does in N6 is of its local policies.
 *
 * [Implementation-defined] Jaime (UPV): with upf.mbs.multicast_router the UPF joins the group in the input interface as an IGMP or
 * MLD host when the first PDU session joins it, and leaves it with the last one. It has no routing protocol such as PIM. Without
 * that option the data is taken as it comes to the N6 interface. */
static void join_upstream(int family, const uint8_t *group, const uint8_t *source)
{
    int addr_len = upf_group_addr_len(family);
    uint8_t key[2 + 2 * OGS_IPV6_LEN] = { family_index(family), source != NULL };
    upstream_t *upstream = NULL;

    memcpy(key + 2, group, addr_len);
    if (source)
        memcpy(key + 2 + OGS_IPV6_LEN, source, addr_len);
    upstream = ogs_hash_get(upstream_hash, key, sizeof(key));
    if (!upstream) {
        upstream = ogs_calloc(1, sizeof(*upstream));
        ogs_assert(upstream);
        memcpy(upstream->key, key, sizeof(key));
        ogs_hash_set(upstream_hash, upstream->key, sizeof(upstream->key), upstream);
    }
    upstream->users++;
    if (!upstream->joined && upf_self()->mbs_multicastrouter_activate)
        upstream->joined = multicastrouter_join(family, source, group) == OGS_OK;
}

static void leave_upstream(int family, const uint8_t *group, const uint8_t *source)
{
    int addr_len = upf_group_addr_len(family);
    uint8_t key[2 + 2 * OGS_IPV6_LEN] = { family_index(family), source != NULL };
    upstream_t *upstream = NULL;

    memcpy(key + 2, group, addr_len);
    if (source)
        memcpy(key + 2 + OGS_IPV6_LEN, source, addr_len);
    upstream = ogs_hash_get(upstream_hash, key, sizeof(key));
    ogs_assert(upstream);
    if (--upstream->users)
        return;
    if (upstream->joined)
        multicastrouter_leave(family, source, group);
    ogs_hash_set(upstream_hash, upstream->key, sizeof(upstream->key), NULL);
    ogs_free(upstream);
}

/* === The replication trees ============================================ */

static channel_t *channel_find(int family, const uint8_t *group)
{
    uint8_t key[1 + OGS_IPV6_LEN] = { family_index(family) };

    memcpy(key + 1, group, upf_group_addr_len(family));
    return ogs_hash_get(channel_hash, key, sizeof(key));
}

static member_t *member_add(upf_iptv_t *iptv, upf_group_t *group)
{
    int family = group->router->family;
    channel_t *channel = channel_find(family, group->addr);
    member_t *member = NULL;

    if (!channel) {
        channel = ogs_calloc(1, sizeof(*channel));
        ogs_assert(channel);
        channel->key[0] = family_index(family);
        memcpy(channel->key + 1, group->addr, upf_group_addr_len(family));
        ogs_list_init(&channel->member_list);
        ogs_hash_set(channel_hash, channel->key, sizeof(channel->key), channel);
    }
    member = ogs_calloc(1, sizeof(*member));
    ogs_assert(member);
    member->channel = channel;
    member->iptv = iptv;
    member->group = group;
    ogs_list_add(&channel->member_list, member);
    group->data = member;
    return member;
}

static void member_remove(upf_group_t *group)
{
    member_t *member = group->data;
    channel_t *channel = NULL;

    if (!member)
        return;
    channel = member->channel;
    ogs_list_remove(&channel->member_list, member);
    ogs_free(member);
    group->data = NULL;
    if (ogs_list_empty(&channel->member_list)) {
        ogs_hash_set(channel_hash, channel->key, sizeof(channel->key), NULL);
        ogs_free(channel);
    }
}

/* === The reports to the SMF =========================================== */

static void send_report(upf_iptv_t *iptv)
{
    upf_sess_t *sess = upf_sess_find_by_id(iptv->sess_id);
    ogs_pfcp_user_plane_report_t report;

    if (!iptv->num_of_join && !iptv->num_of_leave)
        return;
    ogs_assert(sess);
    memset(&report, 0, sizeof(report));
    report.type.usage_report = 1;
    report.num_of_usage_report = 1;
    report.usage_report[0].id = iptv->urr_id;
    report.usage_report[0].seqn = sess->urr_acc[iptv->urr_id - 1].report_seqn++;
    report.usage_report[0].rep_trigger.ip_multicast_join_leave = 1;
    report.join = iptv->join;
    report.num_of_join = iptv->num_of_join;
    report.leave = iptv->leave;
    report.num_of_leave = iptv->num_of_leave;
    ogs_assert(OGS_OK == upf_pfcp_send_session_report_request(sess, &report));
    iptv->num_of_join = iptv->num_of_leave = 0;
}

/* The URR that asks for the joins and leaves of a flow, 0 if there is none */
static ogs_pfcp_urr_id_t urr_of(upf_sess_t *sess, const upf_group_t *group, const uint8_t *source)
{
    ogs_pfcp_pdr_t *pdr = uplink_pdr_of(sess, group->router->family, group->addr, source);
    int i;

    for (i = 0; pdr && i < pdr->num_of_urr; i++)
        if (pdr->urr[i]->rep_triggers.ip_multicast_join_leave)
            return pdr->urr[i]->id;
    return 0;
}

static void add_to_report(upf_iptv_t *iptv, ogs_pfcp_urr_id_t urr_id, bool is_join, const upf_group_t *group, const uint8_t *source)
{
    int family = group->router->family, addr_len = upf_group_addr_len(family);
    ogs_pfcp_ip_multicast_flow_t *flow = is_join ? iptv->join : iptv->leave;
    int *num = is_join ? &iptv->num_of_join : &iptv->num_of_leave;
    ogs_ip_t group_ip, source_ip;

    memset(&group_ip, 0, sizeof(group_ip));
    group_ip.len = addr_len;
    group_ip.ipv4 = family == AF_INET;
    group_ip.ipv6 = family == AF_INET6;
    source_ip = group_ip;
    memcpy(family == AF_INET ? (void *)&group_ip.addr : (void *)group_ip.addr6, group->addr, addr_len);
    if (source)
        memcpy(family == AF_INET ? (void *)&source_ip.addr : (void *)source_ip.addr6, source, addr_len);

    if (iptv->urr_id != urr_id)
        send_report(iptv);
    iptv->urr_id = urr_id;
    /* another source of the flow before it */
    if (source && *num && flow[*num - 1].num_of_source && flow[*num - 1].num_of_source < OGS_PFCP_MAX_SOURCE_OF_IP_MULTICAST_FLOW &&
            !memcmp(&flow[*num - 1].group.start, &group_ip, sizeof(group_ip))) {
        flow[*num - 1].source[flow[*num - 1].num_of_source++].addr = source_ip;
        return;
    }
    if (*num == OGS_PFCP_MAX_IP_MULTICAST_FLOW)
        send_report(iptv);
    ogs_pfcp_ip_multicast_flow_set(&flow[(*num)++], &group_ip, source ? &source_ip : NULL);
}

static void flow_changed(upf_iptv_t *iptv, upf_sess_t *sess, upf_group_t *group, bool join, const uint8_t *source)
{
    member_t *member = group->data;
    ogs_pfcp_urr_id_t urr_id = urr_of(sess, group, source);

    if (join) {
        join_upstream(group->router->family, group->addr, source);
        member->urr_id = urr_id;
    } else {
        leave_upstream(group->router->family, group->addr, source);
        /* the rule that the flow was joined with may be gone, and its URR not */
        if (!urr_id && member->urr_id && ogs_pfcp_urr_find(&sess->pfcp, member->urr_id))
            urr_id = member->urr_id;
    }
    if (urr_id && !iptv->ending)
        add_to_report(iptv, urr_id, join, group, source);
}

/* === IGMP and MLD ===================================================== */

static bool is_allowed(void *data, int family, const uint8_t *group, const uint8_t *source)
{
    upf_iptv_t *iptv = data;

    return join_is_accepted(upf_sess_find_by_id(iptv->sess_id), family, group, source);
}

static void changed(void *data, upf_group_t *group, bool join, bool any, int num_of_source, const uint8_t *source)
{
    upf_iptv_t *iptv = data;
    upf_sess_t *sess = upf_sess_find_by_id(iptv->sess_id);
    member_t *member = group->data ? group->data : member_add(iptv, group);
    char buf[OGS_ADDRSTRLEN];
    int i;

    ogs_assert(sess);
    member->known_source = false;
    ogs_debug("A PDU session of [%s] %s the multicast group [%s], %s", sess->apn_dnn ? sess->apn_dnn : "",
            join ? "joins" : "leaves", inet_ntop(group->router->family, group->addr, buf, sizeof(buf)),
            any ? "any source" : "some of its sources");
    if (any)
        flow_changed(iptv, sess, group, join, NULL);
    for (i = 0; i < num_of_source; i++)
        flow_changed(iptv, sess, group, join, source + i * upf_group_addr_len(group->router->family));
}

static void removed(void *data, upf_group_t *group)
{
    member_remove(group);
}

/* The queries go to the UE as the data of the default QoS flow.
 *
 * [Implementation-defined] Jaime (UPV): from the gateway of the subnet of the UE, or from fe80::1 for MLD. A General Query is not
 * sent to a PDU session without user plane that has joined no group: it would have the UE paged for nothing. */
static void send_query(void *data, upf_group_query_t *query)
{
    static const uint8_t router_link_local[OGS_IPV6_LEN] = { 0xfe, 0x80, [OGS_IPV6_LEN - 1] = 1 };
    upf_iptv_t *iptv = data;
    upf_sess_t *sess = upf_sess_find_by_id(iptv->sess_id);
    ogs_pfcp_pdr_t *pdr = NULL;
    ogs_pkbuf_t *pkbuf = NULL;

    ogs_assert(sess);
    pdr = default_downlink_pdr(sess);
    if (!pdr)
        return;
    if (!(pdr->far->apply_action & OGS_PFCP_APPLY_ACTION_FORW) && !query->group &&
            !iptv->router[family_index(query->family)].num_of_group)
        return;
    query->from = query->family == AF_INET ? (uint8_t *)sess->ipv4->subnet->gw.sub : router_link_local;

    pkbuf = ogs_pkbuf_alloc(NULL, OGS_TUN_MAX_HEADROOM + UPF_GROUP_QUERY_MAX_LEN);
    ogs_assert(pkbuf);
    ogs_pkbuf_reserve(pkbuf, OGS_TUN_MAX_HEADROOM);
    ogs_pkbuf_put(pkbuf, UPF_GROUP_QUERY_MAX_LEN);
    ogs_pkbuf_trim(pkbuf, upf_igmp_mld_build_query(pkbuf->data, UPF_GROUP_QUERY_MAX_LEN, query));
    upf_gtp_send_downlink(sess, pdr, NULL, pkbuf);
}

static const upf_group_router_ops_t router_ops = {
    .is_allowed = is_allowed,
    .changed = changed,
    .removed = removed,
    .send_query = send_query,
};

/* === The PDU session ================================================== */

static void timer_expired(void *data);

static void start_timer(upf_iptv_t *iptv, ogs_time_t now, ogs_time_t due)
{
    ogs_timer_start(iptv->timer, due > now ? due - now : 1);
}

/* What is due of each router, and the timer until the next time */
static void run(upf_iptv_t *iptv)
{
    ogs_time_t now = ogs_get_monotonic_time(), due = 0;
    int i;

    for (i = 0; i < NUM_OF_FAMILY; i++)
        if (iptv->has[i]) {
            ogs_time_t next = upf_group_router_run(&iptv->router[i], now);

            if (!due || next < due)
                due = next;
        }
    send_report(iptv);
    start_timer(iptv, now, due);
}

static void timer_expired(void *data)
{
    upf_sess_t *sess = upf_sess_find_by_id(OGS_POINTER_TO_UINT(data));

    if (sess && sess->iptv)
        run(sess->iptv);
}

static upf_iptv_t *iptv_add(upf_sess_t *sess)
{
    upf_iptv_t *iptv = ogs_calloc(1, sizeof(*iptv));

    ogs_assert(iptv);
    iptv->sess_id = sess->id;
    iptv->timer = ogs_timer_add(ogs_app()->timer_mgr, timer_expired, OGS_UINT_TO_POINTER(sess->id));
    if (!iptv->timer) {
        ogs_error("No timer is left for the IP multicast of a PDU session");
        ogs_free(iptv);
        return NULL;
    }
    return iptv;
}

static void iptv_remove(upf_sess_t *sess)
{
    upf_iptv_t *iptv = sess->iptv;
    int i;

    for (i = 0; i < NUM_OF_FAMILY; i++)
        if (iptv->has[i])
            upf_group_router_final(&iptv->router[i]);
    ogs_timer_delete(iptv->timer);
    ogs_free(iptv);
    sess->iptv = NULL;
}

/* The PDU session has an address of \p family and rules for its joins */
static bool is_controlled(upf_sess_t *sess, int family)
{
    ogs_pfcp_pdr_t *pdr = NULL;

    if (family == AF_INET ? !sess->ipv4 : !sess->ipv6)
        return false;
    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (controls(pdr, family))
            return true;
    return false;
}

static void forget_pdrs(upf_group_router_t *router)
{
    upf_group_t *group = NULL;

    ogs_list_for_each(&router->group_list, group)
        if (group->data)
            ((member_t *)group->data)->known_source = false;
}

void upf_iptv_update(upf_sess_t *sess)
{
    static const int families[NUM_OF_FAMILY] = { AF_INET, AF_INET6 };
    ogs_time_t now = ogs_get_monotonic_time();
    upf_iptv_t *iptv = NULL;
    uint64_t digest;
    int i;

    ogs_assert(sess);

    if (!config()->enabled)
        return;
    if (!is_controlled(sess, AF_INET) && !is_controlled(sess, AF_INET6)) {
        if (sess->iptv) {
            /* the reports, if their URR is still there, go before what they are of */
            for (i = 0; i < NUM_OF_FAMILY; i++)
                if (sess->iptv->has[i])
                    upf_group_router_final(&sess->iptv->router[i]);
            send_report(sess->iptv);
            iptv_remove(sess);
        }
        return;
    }
    if (!sess->iptv)
        sess->iptv = iptv_add(sess);
    iptv = sess->iptv;
    if (!iptv)
        return;

    digest = digest_of_rules(sess);
    for (i = 0; i < NUM_OF_FAMILY; i++) {
        bool has = is_controlled(sess, families[i]);

        if (iptv->has[i])
            forget_pdrs(&iptv->router[i]);
        if (has && !iptv->has[i])
            upf_group_router_init(&iptv->router[i], families[i], &config()->router, &router_ops, iptv, now);
        else if (!has && iptv->has[i])
            upf_group_router_final(&iptv->router[i]);
        else if (has && digest != iptv->digest)
            upf_group_router_policy_changed(&iptv->router[i], now);
        iptv->has[i] = has;
    }
    send_report(iptv);
    if (digest != iptv->digest)
        start_timer(iptv, now, now);
    iptv->digest = digest;
}

void upf_iptv_release(upf_sess_t *sess)
{
    ogs_assert(sess);

    if (sess->iptv) {
        sess->iptv->ending = true;
        iptv_remove(sess);
    }
}

/* === The packets ====================================================== */

/* RFC 9776 clause 9.2: an IGMP report from 0.0.0.0 is accepted */
static bool is_source_accepted(upf_sess_t *sess, const upf_group_message_t *message)
{
    static const uint8_t unspecified[OGS_IPV4_LEN];

    if (message->family == AF_INET && !memcmp(message->source, unspecified, OGS_IPV4_LEN))
        return true;
    return upf_gtp_is_source_of(sess, message->family, message->source);
}

bool upf_iptv_receive_uplink(upf_sess_t *sess, const ogs_gtp2_header_desc_t *header_desc, ogs_pkbuf_t *pkbuf)
{
    upf_iptv_t *iptv = NULL;
    ogs_pfcp_pdr_t *pdr = NULL;
    upf_group_message_t message;
    int family;

    ogs_assert(sess);
    ogs_assert(header_desc);
    ogs_assert(pkbuf);

    iptv = sess->iptv;
    if (!iptv || !pkbuf->len || !upf_igmp_mld_is(pkbuf->data, pkbuf->len))
        return false;
    family = ((uint8_t *)pkbuf->data)[0] >> 4 == 4 ? AF_INET : AF_INET6;
    if (!iptv->has[family_index(family)])
        return false;

    ogs_list_for_each(&sess->pfcp.pdr_list, pdr)
        if (controls(pdr, family) && pdr->f_teid.teid == header_desc->teid &&
                (!pdr->qfi || pdr->qfi == header_desc->qos_flow_identifier))
            break;
    if (!pdr)
        return false;
    if (pdr->qer && (pdr->qer->gate_status.uplink == OGS_PFCP_GATE_CLOSE ||
                !ogs_pfcp_qer_rate_allow(pdr->qer, false, pkbuf->len, ogs_get_monotonic_time(), upf_self()->qer_averaging_window)))
        return true;
    if (upf_igmp_mld_parse(&message, pkbuf->data, pkbuf->len) != OGS_OK)
        return true;
    if (!is_source_accepted(sess, &message)) {
        ogs_warn("IGMP or MLD message dropped, its source address is not of the UE");
        return true;
    }

    upf_group_router_receive(&iptv->router[family_index(family)], &message, ogs_get_monotonic_time());
    run(iptv);
    return true;
}

/* TS 29.244 V19.6.0 clause 5.25: “When receiving downlink IP multicast traffic, the UPF shall replicate the traffic towards each PDU session that has joined the corresponding IP multicast group and that is provisioned with a DL PDR enabling the forwarding of the corresponding IP multicast traffic.”
 *
 * [Implementation-defined] Jaime (UPV): a source that the uplink rules deny is not delivered either to a UE that asked for any
 * source of the group. */
static ogs_pfcp_pdr_t *pdr_for_source(member_t *member, upf_sess_t *sess, const uint8_t *source)
{
    int family = member->group->router->family, addr_len = upf_group_addr_len(family);

    if (!member->known_source || memcmp(member->source, source, addr_len)) {
        member->known_source = true;
        memcpy(member->source, source, addr_len);
        member->pdr = join_is_accepted(sess, family, member->group->addr, source) ?
            downlink_pdr_of(sess, family, member->group->addr, source) : NULL;
    }
    return member->pdr;
}

bool upf_iptv_deliver(ogs_pkbuf_t *pkbuf)
{
    const uint8_t *packet = NULL, *source = NULL, *group = NULL;
    channel_t *channel = NULL;
    member_t *member = NULL;
    int family;

    ogs_assert(pkbuf);

    if (!config()->enabled || !pkbuf->len)
        return false;
    packet = pkbuf->data;
    if (packet[0] >> 4 == 4 && pkbuf->len >= 20) {
        family = AF_INET;
        source = packet + 12;
        group = packet + 16;
        if ((group[0] & 0xf0) != 0xe0)
            return false;
    } else if (packet[0] >> 4 == 6 && pkbuf->len >= 40) {
        family = AF_INET6;
        source = packet + 8;
        group = packet + 24;
        if (group[0] != 0xff)
            return false;
    } else {
        return false;
    }
    channel = channel_find(family, group);
    if (!channel)
        return false;

    ogs_list_for_each(&channel->member_list, member) {
        upf_sess_t *sess = NULL;
        ogs_pfcp_pdr_t *pdr = NULL;

        if (!upf_group_wants(member->group, source))
            continue;
        sess = upf_sess_find_by_id(member->iptv->sess_id);
        ogs_assert(sess);
        pdr = pdr_for_source(member, sess, source);
        if (pdr)
            upf_gtp_deliver_copy(sess, pdr, NULL, pkbuf);
    }
    return true;
}
