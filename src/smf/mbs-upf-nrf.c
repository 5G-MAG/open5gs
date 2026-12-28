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

#include "mbs-upf-nrf.h"
#include "mbs-nrf.h"
#include "pfcp-path.h"

/* A PFCP peer that comes from the NRF. It stays when the MB-UPF leaves, since MBS sessions may still have it. */
typedef struct learnt_s {
    ogs_lnode_t lnode;
    ogs_pfcp_node_t *node;
    bool stopped;       /* it left the NRF without a PFCP association */
} learnt_t;

static bool enabled;
static char *serving_area;
static OGS_LIST(learnt_list);

/* === Configuration === */

bool smf_mbs_upf_nrf_parse_config(ogs_yaml_iter_t *iter)
{
    ogs_assert(iter);

    if (ogs_yaml_iter_type(iter) != YAML_MAPPING_NODE) {
        ogs_error("`smf.mbUpfDiscovery` has no `enabled`");
        return false;
    }
    while (ogs_yaml_iter_next(iter)) {
        const char *key = ogs_yaml_iter_key(iter), *v = ogs_yaml_iter_value(iter);

        ogs_assert(key);
        if (!strcmp(key, "enabled") && v && (!strcmp(v, "true") || !strcmp(v, "false"))) {
            enabled = !strcmp(v, "true");
        } else if (!strcmp(key, "servingArea") && v && *v && !serving_area) {
            serving_area = ogs_strdup(v);
        } else {
            ogs_error("`smf.mbUpfDiscovery.%s` [%s] is not valid: enabled is true or false, and servingArea a string", key,
                    v ? v : "");
            return false;
        }
    }
    return true;
}

bool smf_mbs_upf_nrf_enabled(void)
{
    return enabled;
}

void smf_mbs_upf_nrf_open(void)
{
    if (enabled)
        ogs_sbi_subscription_spec_add(OpenAPI_nf_type_MB_UPF, OpenAPI_service_name_NULL);
}

void smf_mbs_upf_nrf_final(void)
{
    learnt_t *learnt = NULL, *next = NULL;

    ogs_list_for_each_safe(&learnt_list, next, learnt) {
        ogs_list_remove(&learnt_list, learnt);
        ogs_free(learnt);
    }
    if (serving_area)
        ogs_free(serving_area);
    serving_area = NULL;
    enabled = false;
}

/* === PFCP peers === */

static learnt_t *find_learnt(const ogs_pfcp_node_t *node);
static ogs_pfcp_node_t *node_of(ogs_sbi_nf_instance_t *nf_instance);
static void learn(ogs_sbi_nf_instance_t *nf_instance);

void smf_mbs_upf_nrf_sync(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    if (!enabled)
        return;

    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance) {
        ogs_pfcp_node_t *node = NULL;
        learnt_t *learnt = NULL;

        if (nf_instance->nf_type != OpenAPI_nf_type_MB_UPF)
            continue;
        node = node_of(nf_instance);
        if (!node) {
            learn(nf_instance);
            continue;
        }
        learnt = find_learnt(node);
        if (learnt && learnt->stopped) {
            learnt->stopped = false;
            smf_pfcp_node_associate_again(node);
        }
    }
}

static bool has_address(const ogs_pfcp_node_t *node, const ogs_sbi_nf_instance_t *nf_instance)
{
    const ogs_sockaddr_t *addr = NULL;
    int i;

    for (addr = node->addr_list ? node->addr_list : node->config_addr; addr; addr = addr->next) {
        for (i = 0; i < nf_instance->num_of_ipv4; i++)
            if (ogs_sockaddr_is_equal_addr(addr, nf_instance->ipv4[i]))
                return true;
        for (i = 0; i < nf_instance->num_of_ipv6; i++)
            if (ogs_sockaddr_is_equal_addr(addr, nf_instance->ipv6[i]))
                return true;
        if (nf_instance->fqdn && addr->hostname && !ogs_strcasecmp(addr->hostname, nf_instance->fqdn))
            return true;
    }
    return false;
}

static ogs_pfcp_node_t *node_of(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_pfcp_node_t *node = NULL;

    ogs_list_for_each(&ogs_pfcp_self()->pfcp_peer_list, node)
        if (has_address(node, nf_instance))
            return node;
    return NULL;
}

/* “If the type of Network Function is MB-UPF, the addressing information is for the MB-UPF N4mb interface.”
 * (TS 29.510 V19.8.0 table 6.1.6.2.2-1, NOTE 2) */
static ogs_sockaddr_t *n4mb_address(ogs_sbi_nf_instance_t *nf_instance)
{
    uint16_t port = ogs_pfcp_self()->pfcp_port;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;

    if (nf_instance->num_of_ipv4 && ogs_pfcp_self()->pfcp_addr) {
        ogs_assert(OGS_OK == ogs_copyaddrinfo(&addr, nf_instance->ipv4[0]));
        addr->ogs_sin_port = htobe16(port);
        return addr;
    }
    if (nf_instance->num_of_ipv6 && ogs_pfcp_self()->pfcp_addr6) {
        ogs_assert(OGS_OK == ogs_copyaddrinfo(&addr6, nf_instance->ipv6[0]));
        addr6->ogs_sin_port = htobe16(port);
        return addr6;
    }
    if (nf_instance->fqdn && ogs_addaddrinfo(&addr, AF_UNSPEC, nf_instance->fqdn, port, 0) == OGS_OK)
        return addr;
    return NULL;
}

static void learn(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sockaddr_t *addr = n4mb_address(nf_instance);
    ogs_pfcp_node_t *node = NULL;
    learnt_t *learnt = NULL;

    if (!addr) {
        ogs_error("[%s] MB-UPF without an address for N4mb that the MB-SMF can use", nf_instance->id);
        return;
    }
    node = ogs_pfcp_node_new(addr);
    if (!node) {
        ogs_error("[%s] No memory for the PFCP peer", nf_instance->id);
        ogs_freeaddrinfo(addr);
        return;
    }
    learnt = ogs_calloc(1, sizeof(*learnt));
    ogs_assert(learnt);
    learnt->node = node;
    ogs_list_add(&learnt_list, learnt);
    ogs_list_add(&ogs_pfcp_self()->pfcp_peer_list, node);
    ogs_info("[%s] MB-UPF found in the NRF [%s]", nf_instance->id, ogs_sockaddr_to_string_static(node->addr_list));
    smf_pfcp_node_associate(node);
}

static learnt_t *find_learnt(const ogs_pfcp_node_t *node)
{
    learnt_t *learnt = NULL;

    ogs_list_for_each(&learnt_list, learnt)
        if (learnt->node == node)
            return learnt;
    return NULL;
}

bool smf_mbs_upf_nrf_is_learnt(const ogs_pfcp_node_t *node)
{
    return find_learnt(node) != NULL;
}

bool smf_mbs_upf_nrf_is_to_associate(const ogs_pfcp_node_t *node)
{
    learnt_t *learnt = find_learnt(node);

    if (learnt)
        learnt->stopped = !smf_mbs_upf_nrf_find(node);
    return !learnt || !learnt->stopped;
}

/* === Selection === */

ogs_sbi_nf_instance_t *smf_mbs_upf_nrf_find(const ogs_pfcp_node_t *node)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(node);

    if (!enabled)
        return NULL;
    ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance)
        if (nf_instance->nf_type == OpenAPI_nf_type_MB_UPF && has_address(node, nf_instance))
            return nf_instance;
    return NULL;
}

/* \p option points to what the MBS session has: it is not to be freed */
static void build_option(ogs_sbi_discovery_option_t *option, const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai)
{
    memset(option, 0, sizeof(*option));
    option->num_of_snssais = 1;
    option->snssais[0] = mbs_sess->has_s_nssai ? mbs_sess->s_nssai : *smf_mbs_default_s_nssai();
    option->dnn = mbs_sess->dnn;
    if (tai) {
        option->tai_presence = true;
        option->tai = *tai;
    }
    /* [Implementation-defined] Jaime (UPV): without `smf.mbUpfDiscovery.servingArea` the MB-SMF does not know its own, and the
     * MB-UPFs that name some are for others. */
    option->mbsmf_serving_area = serving_area ? serving_area : (char *)"";
}

bool smf_mbs_upf_nrf_serves(ogs_sbi_nf_instance_t *nf_instance, const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai,
        uint32_t *priority)
{
    ogs_sbi_discovery_option_t option;
    ogs_sbi_nf_info_t *nf_info = NULL;
    int lowest = -1;

    ogs_assert(nf_instance);
    ogs_assert(mbs_sess);

    build_option(&option, mbs_sess, tai);
    if (!ogs_sbi_discovery_option_mbs_info_is_matched(nf_instance, &option))
        return false;
    if (!priority)
        return true;

    /* TS 29.510 V19.8.0 clause 6.1.6.2.2: “Priority in xxxInfo parameter shall only be used to determine the relative priority
     * among NF instances with the same priority at NFProfile/NFService.” */
    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type != OpenAPI_nf_type_MB_UPF || !ogs_sbi_mb_upf_info_is_matched(nf_info->mb_upf.info, &option))
            continue;
        if (lowest < 0 || (nf_info->mb_upf.info->is_priority ? nf_info->mb_upf.info->priority : 0) < lowest)
            lowest = nf_info->mb_upf.info->is_priority ? nf_info->mb_upf.info->priority : 0;
    }
    *priority = ((uint32_t)ogs_min(ogs_max(nf_instance->priority, 0), 0xffff) << 16) |
        (uint32_t)ogs_min(ogs_max(lowest, 0), 0xffff);
    return true;
}

static bool list_tac_ranges(const OpenAPI_tai_range_t *range, void (*found)(void *data, const ogs_5gs_tai_t *tai), void *data);

bool smf_mbs_upf_nrf_for_each_tai(ogs_sbi_nf_instance_t *nf_instance, const smf_mbs_sess_t *mbs_sess,
        void (*found)(void *data, const ogs_5gs_tai_t *tai), void *data)
{
    ogs_sbi_discovery_option_t option;
    ogs_sbi_nf_info_t *nf_info = NULL;
    bool has_info = false;

    ogs_assert(nf_instance);
    ogs_assert(mbs_sess);
    ogs_assert(found);

    build_option(&option, mbs_sess, NULL);
    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        OpenAPI_mb_upf_info_t *info = nf_info->mb_upf.info;
        OpenAPI_lnode_t *node = NULL;

        if (nf_info->nf_type != OpenAPI_nf_type_MB_UPF || !ogs_sbi_mb_upf_info_is_matched(info, &option))
            continue;
        if ((!info->tai_list || !info->tai_list->count) && (!info->tai_range_list || !info->tai_range_list->count))
            return false;
        has_info = true;
        OpenAPI_list_for_each(info->tai_list, node) {
            OpenAPI_tai_t *Tai = node->data;
            ogs_5gs_tai_t tai;

            if (!Tai || !Tai->plmn_id || !Tai->tac)
                continue;
            memset(&tai, 0, sizeof(tai));
            ogs_sbi_parse_plmn_id(&tai.plmn_id, Tai->plmn_id);
            tai.tac = ogs_uint24_from_string_hexadecimal(Tai->tac);
            found(data, &tai);
        }
        OpenAPI_list_for_each(info->tai_range_list, node)
            if (!list_tac_ranges(node->data, found, data))
                return false;
    }
    return has_info;
}

/* A range by a pattern, or a longer one than a network has of TAIs of an MB-UPF, is not listed */
#define MAX_TACS_OF_RANGE 1024

static bool list_tac_ranges(const OpenAPI_tai_range_t *range, void (*found)(void *data, const ogs_5gs_tai_t *tai), void *data)
{
    OpenAPI_lnode_t *node = NULL;

    if (!range || !range->plmn_id)
        return false;
    OpenAPI_list_for_each(range->tac_range_list, node) {
        OpenAPI_tac_range_t *tacs = node->data;
        ogs_5gs_tai_t tai;
        uint32_t tac, last;

        if (!tacs || !tacs->start || !tacs->end)
            return false;
        memset(&tai, 0, sizeof(tai));
        ogs_sbi_parse_plmn_id(&tai.plmn_id, range->plmn_id);
        tac = ogs_uint24_from_string_hexadecimal(tacs->start).v;
        last = ogs_uint24_from_string_hexadecimal(tacs->end).v;
        if (last >= tac + MAX_TACS_OF_RANGE)
            return false;
        for (; tac <= last; tac++) {
            tai.tac.v = tac;
            found(data, &tai);
        }
    }
    return true;
}
