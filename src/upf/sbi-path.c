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

#include "context.h"
#include "sbi-path.h"

/* The NF instance of the MB-UPF collocated with this UPF, NULL when no MbUpfInfo is configured. */
static ogs_sbi_nf_instance_t *mbs_nf_instance = NULL;

/* A copy of one address, as the NF profile lists it (the port is not part of it). */
static void add_address(ogs_sbi_nf_instance_t *nf_instance, const ogs_sockaddr_t *source)
{
    ogs_sockaddr_t single, *addr = NULL;

    single = *source;
    single.next = NULL;

    if (single.ogs_sa_family == AF_INET && nf_instance->num_of_ipv4 < OGS_SBI_MAX_NUM_OF_IP_ADDRESS) {
        ogs_assert(OGS_OK == ogs_copyaddrinfo(&addr, &single));
        nf_instance->ipv4[nf_instance->num_of_ipv4++] = addr;
    } else if (single.ogs_sa_family == AF_INET6 && nf_instance->num_of_ipv6 < OGS_SBI_MAX_NUM_OF_IP_ADDRESS) {
        ogs_assert(OGS_OK == ogs_copyaddrinfo(&addr, &single));
        nf_instance->ipv6[nf_instance->num_of_ipv6++] = addr;
    }
}

static void add_addresses(ogs_sbi_nf_instance_t *nf_instance, ogs_sockaddr_t *advertise, ogs_list_t *servers)
{
    ogs_socknode_t *node = NULL;
    ogs_sockaddr_t *addr = NULL;

    if (advertise) {
        for (addr = advertise; addr; addr = addr->next)
            add_address(nf_instance, addr);
        return;
    }
    ogs_list_for_each(servers, node)
        for (addr = node->addr; addr; addr = addr->next)
            add_address(nf_instance, addr);
}

/*
 * The UPF has no SBI server: the address of its NF profile is the one of its PFCP server, which is the address an SMF or
 * MB-SMF that discovers it reaches it at (N4 and N4mb), the advertised one if there is one.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.2.
 */
static void build_instance(ogs_sbi_nf_instance_t *nf_instance)
{
    ogs_sbi_nf_instance_build_default(nf_instance);

    add_addresses(nf_instance, ogs_pfcp_self()->pfcp_advertise, &ogs_pfcp_self()->pfcp_list);
    add_addresses(nf_instance, ogs_pfcp_self()->pfcp_advertise6, &ogs_pfcp_self()->pfcp_list6);
}

/*
 * The PFCP features the MB-UPF supports are the UP Function Features it sets in the PFCP Association Setup Response, from
 * Octet 5, in hexadecimal.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.94.
 */
static char *supported_pfcp_features(void)
{
    int len = ogs_min(ogs_pfcp_self()->up_function_features_len, (int)sizeof(ogs_pfcp_self()->up_function_features));
    char *text = ogs_calloc(1, 2 * len + 1);

    ogs_assert(text);
    ogs_hex_to_ascii(&ogs_pfcp_self()->up_function_features, len, text, 2 * len + 1);
    return text;
}

/*
 * The MB-UPF collocated with this UPF is an NF instance of its own: the profile of the UPF lists it in its
 * collocatedNfInstances, and the other way round, and a consumer finds it by a discovery with its NF type.
 * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.2.99.
 */
static ogs_sbi_nf_instance_t *build_mbs_nf_instance(ogs_sbi_nf_instance_t *upf)
{
    ogs_sbi_nf_instance_t *mbs = NULL;
    ogs_sbi_nf_info_t *nf_info = NULL, *next = NULL;
    ogs_uuid_t uuid;
    char id[OGS_UUID_FORMATTED_LENGTH + 1];

    mbs = ogs_sbi_nf_instance_add();
    ogs_assert(mbs);

    ogs_uuid_get(&uuid);
    ogs_uuid_format(id, &uuid);
    ogs_sbi_nf_instance_set_id(mbs, id);
    ogs_sbi_nf_instance_set_type(mbs, OpenAPI_nf_type_MB_UPF);
    build_instance(mbs);

    /* the MbUpfInfo of upf.mbs.info belongs to the MB-UPF, not to the UPF */
    ogs_list_for_each_safe(&upf->nf_info_list, next, nf_info) {
        if (nf_info->nf_type != OpenAPI_nf_type_MB_UPF)
            continue;
        ogs_list_remove(&upf->nf_info_list, nf_info);
        nf_info->mb_upf.supported_pfcp_features = supported_pfcp_features();
        ogs_list_add(&mbs->nf_info_list, nf_info);
    }

    ogs_list_add(&upf->collocated_nf_list, ogs_collocated_nf_instance_create(mbs->id, OpenAPI_collocated_nf_type_MB_UPF));
    ogs_list_add(&mbs->collocated_nf_list, ogs_collocated_nf_instance_create(upf->id, OpenAPI_collocated_nf_type_UPF));

    return mbs;
}

void upf_sbi_build_nf_instances(void)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_self()->nf_instance;
    ogs_sbi_nf_info_t *nf_info = NULL;

    ogs_assert(nf_instance);

    mbs_nf_instance = NULL;

    build_instance(nf_instance);

    ogs_list_for_each(&nf_instance->nf_info_list, nf_info) {
        if (nf_info->nf_type == OpenAPI_nf_type_MB_UPF) {
            mbs_nf_instance = build_mbs_nf_instance(nf_instance);
            break;
        }
    }
}

ogs_sbi_nf_instance_t *upf_sbi_mbs_nf_instance(void)
{
    return mbs_nf_instance;
}

int upf_sbi_open(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    /* The UPF offers no service: it is registered only when it is configured with an NRF. */
    nf_instance = ogs_sbi_self()->nrf_instance;
    if (!NF_INSTANCE_CLIENT(nf_instance)) {
        ogs_sbi_nf_info_t *nf_info = NULL;

        ogs_list_for_each(&ogs_sbi_self()->nf_instance->nf_info_list, nf_info) {
            if (nf_info->nf_type == OpenAPI_nf_type_MB_UPF) {
                ogs_warn("upf.mbs.info is configured but there is no upf.sbi.client.nrf: the MB-UPF is not registered");
                break;
            }
        }
        return OGS_OK;
    }

    upf_sbi_build_nf_instances();

    /* Initialize SELF NF instance, the NRF NF instance that registers it, and the same for the MB-UPF */
    ogs_sbi_nf_fsm_init(ogs_sbi_self()->nf_instance);
    ogs_sbi_nf_fsm_init(nf_instance);

    if (upf_sbi_mbs_nf_instance()) {
        nf_instance = ogs_sbi_nrf_instance_add_for(upf_sbi_mbs_nf_instance());
        ogs_assert(nf_instance);
        ogs_sbi_nf_fsm_init(nf_instance);
    }

    return OGS_OK;
}

void upf_sbi_close(void)
{
    ogs_sbi_client_stop_all();
    ogs_sbi_server_stop_all();

    mbs_nf_instance = NULL;
}

void upf_sbi_handle_client_event(ogs_event_t *e)
{
    ogs_sbi_response_t *response = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(e);

    response = e->sbi.response;
    ogs_assert(response);
    if (ogs_sbi_parse_response(&message, response) != OGS_OK) {
        ogs_error("cannot parse HTTP response");
        ogs_sbi_message_free(&message);
        ogs_sbi_response_free(response);
        return;
    }

    if (strcmp(message.h.api.version, OGS_SBI_API_V1) != 0) {
        ogs_error("Not supported version [%s]", message.h.api.version);
    } else if (ogs_sbi_service_name_id_from_string(message.h.service.name) == OpenAPI_service_name_nnrf_nfm &&
            message.h.resource.component[0] && !strcmp(message.h.resource.component[0], OGS_SBI_RESOURCE_NAME_NF_INSTANCES)) {
        nf_instance = e->sbi.data;
        ogs_assert(nf_instance);

        /*
         * The FSM of an NF instance may have been finalized by the termination of the daemon (the de-registration), and
         * the response of the NRF to it arrives after that.
         */
        if (OGS_FSM_STATE(&nf_instance->sm)) {
            e->sbi.message = &message;
            ogs_fsm_dispatch(&nf_instance->sm, e);
        } else
            ogs_error("NF instance FSM has been finalized");
    } else {
        ogs_error("Invalid API name [%s] or resource name [%s]", message.h.service.name,
                message.h.resource.component[0] ? message.h.resource.component[0] : "");
    }

    ogs_sbi_message_free(&message);
    ogs_sbi_response_free(response);
}

void upf_sbi_handle_timer_event(ogs_event_t *e)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    ogs_assert(e);

    switch (e->timer_id) {
    case OGS_TIMER_NF_INSTANCE_REGISTRATION_INTERVAL:
    case OGS_TIMER_NF_INSTANCE_HEARTBEAT_INTERVAL:
    case OGS_TIMER_NF_INSTANCE_NO_HEARTBEAT:
    case OGS_TIMER_NF_INSTANCE_VALIDITY:
        nf_instance = e->sbi.data;
        ogs_assert(nf_instance);

        /* the FSM of an NF instance finalized by the termination of the daemon gets no more timer */
        if (!OGS_FSM_STATE(&nf_instance->sm)) {
            ogs_error("NF instance FSM has been finalized");
            break;
        }

        ogs_fsm_dispatch(&nf_instance->sm, e);
        if (OGS_FSM_CHECK(&nf_instance->sm, ogs_sbi_nf_state_exception))
            ogs_error("[%s:%s] State machine exception [%d]", OpenAPI_nf_type_ToString(nf_instance->nf_type),
                    nf_instance->id, e->timer_id);
        break;

    default:
        ogs_error("Unknown timer[%s:%d]", ogs_timer_get_name(e->timer_id), e->timer_id);
        break;
    }
}
