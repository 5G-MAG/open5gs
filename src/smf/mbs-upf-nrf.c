/*
 * Copyright (C) 2026 by 5G-MAG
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
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <limits.h>

#include "mbs-upf-nrf.h"
#include "pfcp-path.h"

/* the first discovery goes 1 second after the start, the NRF client being ready; no clause names it (rule 12) */
#define FIRST_DISCOVERY_DELAY_SEC 1

static bool enabled = false;
static int interval_sec = 0;
static ogs_timer_t *t_discovery = NULL;

/* the DNN strings of the peers added here (a PFCP node keeps pointers), freed when the discovery stops */
static char **owned_dnn = NULL;
static int num_of_owned_dnn = 0;

bool smf_mbs_upf_nrf_configure(const char *enabled_value, const char *interval_value)
{
    char *end = NULL;
    long seconds;

    if (!enabled_value)
        return false;
    if (!strcmp(enabled_value, "false")) {
        enabled = false;
        return true;
    }
    if (strcmp(enabled_value, "true"))
        return false;

    seconds = interval_value ? strtol(interval_value, &end, 10) : 0;
    if (!interval_value || !*interval_value || *end || seconds <= 0 || seconds > INT_MAX)
        return false;

    enabled = true;
    interval_sec = (int)seconds;
    return true;
}

bool smf_mbs_upf_nrf_is_enabled(void)
{
    return enabled;
}

ogs_sbi_request_t *smf_mbs_upf_nrf_build_request(void)
{
    return ogs_nnrf_disc_build_discover(OpenAPI_nf_type_MB_UPF, OpenAPI_nf_type_MB_SMF, NULL);
}

static const char *own_dnn(const char *dnn)
{
    char *copy = ogs_strdup(dnn);

    ogs_assert(copy);
    owned_dnn = ogs_realloc(owned_dnn, sizeof(*owned_dnn) * (num_of_owned_dnn + 1));
    ogs_assert(owned_dnn);
    owned_dnn[num_of_owned_dnn++] = copy;
    return copy;
}

/* the DNNs of the MbUpfInfoList of the profile (once each) in \p node */
static void set_dnn(ogs_pfcp_node_t *node, ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_nf_info_t *nf_info = NULL;
    int i, j, k;

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type != OpenAPI_nf_type_MB_UPF)
            continue;
        for (i = 0; i < nf_info->mb_upf.served.num_of_slice; i++) {
            for (j = 0; j < nf_info->mb_upf.served.slice[i].num_of_dnn; j++) {
                const char *dnn = nf_info->mb_upf.served.slice[i].dnn[j];
                bool known = false;

                if (!dnn)
                    continue;
                for (k = 0; k < node->num_of_dnn; k++) {
                    if (ogs_strcasecmp(node->dnn[k], dnn) == 0)
                        known = true;
                }
                if (known)
                    continue;
                if (node->num_of_dnn >= OGS_MAX_NUM_OF_DNN) {
                    ogs_warn("[%s] More than %d DNNs in the MbUpfInfoList", nf_instance->id, OGS_MAX_NUM_OF_DNN);
                    return;
                }
                node->dnn[node->num_of_dnn++] = own_dnn(dnn);
            }
        }
    }
}

/* the addresses of the profile with the PFCP port, as the configuration of a peer makes them (the filter of the IP versions) */
static ogs_sockaddr_t *pfcp_addr_of(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sockaddr_t *addr = NULL;
    char buf[OGS_ADDRSTRLEN];
    int i, rv;

    for (i = 0; i < nf_instance->num_of_ipv4; i++) {
        rv = ogs_addaddrinfo(&addr, AF_UNSPEC, OGS_ADDR(nf_instance->ipv4[i], buf), (uint16_t)ogs_pfcp_self()->pfcp_port, 0);
        ogs_assert(rv == OGS_OK);
    }
    for (i = 0; i < nf_instance->num_of_ipv6; i++) {
        rv = ogs_addaddrinfo(&addr, AF_UNSPEC, OGS_ADDR(nf_instance->ipv6[i], buf), (uint16_t)ogs_pfcp_self()->pfcp_port, 0);
        ogs_assert(rv == OGS_OK);
    }

    ogs_filter_ip_version(&addr, ogs_global_conf()->parameter.no_ipv4, ogs_global_conf()->parameter.no_ipv6,
            ogs_global_conf()->parameter.prefer_ipv4);
    return addr;
}

static int add_peer(OpenAPI_nf_profile_t *NFProfile, bool start)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_pfcp_node_t *node = NULL;
    ogs_sockaddr_t *addr = NULL;
    int added = 0;

    if (ogs_sbi_nf_instance_find(NFProfile->nf_instance_id)) {
        ogs_warn("[%s] The MB-UPF is an NF instance already, no PFCP peer is made of the profile", NFProfile->nf_instance_id);
        return 0;
    }

    /* the profile is read into an NF instance that lives as long as this */
    nf_instance = ogs_sbi_nf_instance_add();
    if (!nf_instance) {
        ogs_error("[%s] No space for the MB-UPF profile", NFProfile->nf_instance_id);
        return 0;
    }
    ogs_sbi_nf_instance_set_id(nf_instance, NFProfile->nf_instance_id);
    if (ogs_nnrf_nfm_handle_nf_profile(nf_instance, NFProfile) == false) {
        ogs_error("[%s] Invalid MB-UPF profile", NFProfile->nf_instance_id);
        goto done;
    }

    addr = pfcp_addr_of(nf_instance);
    if (!addr) {
        ogs_warn("[%s] The MB-UPF profile has no address to make a PFCP peer of", NFProfile->nf_instance_id);
        goto done;
    }

    if (ogs_pfcp_node_find(&ogs_pfcp_self()->pfcp_peer_list, NULL, addr)) {
        ogs_debug("[%s] PFCP peer %s exists", NFProfile->nf_instance_id, ogs_sockaddr_to_string_static(addr));
        ogs_freeaddrinfo(addr);
        goto done;
    }

    node = ogs_pfcp_node_new(addr);    /* the node keeps addr */
    ogs_assert(node);
    set_dnn(node, nf_instance);
    ogs_list_add(&ogs_pfcp_self()->pfcp_peer_list, node);
    ogs_info("[%s] (NRF-discover) MB-UPF PFCP peer added %s [%d DNN]", NFProfile->nf_instance_id,
            ogs_sockaddr_to_string_static(addr), node->num_of_dnn);

    if (start)
        smf_pfcp_peer_start(node);
    added = 1;

done:
    ogs_sbi_nf_instance_remove(nf_instance);
    return added;
}

int smf_mbs_upf_nrf_add_peers(OpenAPI_search_result_t *SearchResult, bool start)
{
    OpenAPI_lnode_t *node = NULL;
    int added = 0;

    ogs_assert(SearchResult);

    OpenAPI_list_for_each(SearchResult->nf_instances, node) {
        OpenAPI_nf_profile_t *NFProfile = node->data;

        if (!NFProfile || NFProfile->nf_type != OpenAPI_nf_type_MB_UPF)
            continue;
        if (!NFProfile->nf_instance_id || !NFProfile->nf_status) {
            ogs_error("Invalid MB-UPF profile: no NFInstanceId or NFStatus");
            continue;
        }
        added += add_peer(NFProfile, start);
    }

    return added;
}

void smf_mbs_upf_nrf_handle_discover(ogs_sbi_message_t *recvmsg)
{
    ogs_assert(recvmsg);

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK) {
        ogs_warn("(MB-UPF discovery) HTTP response error [%d]", recvmsg->res_status);
        return;
    }
    if (!recvmsg->SearchResult || !recvmsg->SearchResult->nf_instances) {
        ogs_debug("(MB-UPF discovery) No MB-UPF instance");
        return;
    }

    smf_mbs_upf_nrf_add_peers(recvmsg->SearchResult, true);
}

static void send_discovery(void)
{
    ogs_sbi_nf_instance_t *nrf = ogs_sbi_self()->nrf_instance;
    ogs_sbi_client_t *client = nrf ? NF_INSTANCE_CLIENT(nrf) : NULL;
    ogs_sbi_request_t *request = NULL;

    if (!client) {
        ogs_warn("(MB-UPF discovery) No NRF client");
        return;
    }
    request = smf_mbs_upf_nrf_build_request();
    if (!request) {
        ogs_error("(MB-UPF discovery) The request cannot be built");
        return;
    }
    /* no SBI transaction: the response is told from those of the discovery of a PDU session by the data of its event */
    if (!ogs_sbi_client_send_request(client, ogs_sbi_client_handler, request, NULL))
        ogs_warn("(MB-UPF discovery) The request cannot be sent");
    ogs_sbi_request_free(request);
}

/* The SMF runs its timers and its events in one thread (smf_main()): the discovery is sent from the timer */
static void discovery_timer_cb(void *data)
{
    ogs_assert(t_discovery);
    ogs_timer_start(t_discovery, ogs_time_from_sec(interval_sec));
    send_discovery();
}

void smf_mbs_upf_nrf_open(void)
{
    if (!enabled)
        return;

    if (!ogs_sbi_self()->nrf_instance) {
        ogs_error("`smf.mbsUpfDiscovery` needs the NRF: `smf.sbi.client.nrf` is not configured");
        return;
    }

    t_discovery = ogs_timer_add(ogs_app()->timer_mgr, discovery_timer_cb, NULL);
    ogs_assert(t_discovery);
    ogs_timer_start(t_discovery, ogs_time_from_sec(FIRST_DISCOVERY_DELAY_SEC));
}

void smf_mbs_upf_nrf_close(void)
{
    int i;

    if (t_discovery) {
        ogs_timer_delete(t_discovery);
        t_discovery = NULL;
    }

    for (i = 0; i < num_of_owned_dnn; i++)
        ogs_free(owned_dnn[i]);
    if (owned_dnn)
        ogs_free(owned_dnn);
    owned_dnn = NULL;
    num_of_owned_dnn = 0;
}
