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

#include "sbi-path.h"
#include "northbound.h"

int nef_sbi_open(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    /* Initialize SELF NF instance */
    nf_instance = ogs_sbi_self()->nf_instance;
    ogs_assert(nf_instance);
    ogs_sbi_nf_fsm_init(nf_instance);

    /* Build NF instance information. It will be transmitted to NRF. */
    ogs_sbi_nf_instance_build_default(nf_instance);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SCP);

    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_AF);

    /* Build NF service information. It will be transmitted to NRF. */
    nef_northbound_register(nf_instance);

    /* Initialize NRF NF Instance */
    nf_instance = ogs_sbi_self()->nrf_instance;
    if (nf_instance)
        ogs_sbi_nf_fsm_init(nf_instance);

    /* Setup Subscription-Data */
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_SEPP, OpenAPI_service_name_NULL);

    if (ogs_sbi_server_start_all(ogs_sbi_server_handler) != OGS_OK)
        return OGS_ERROR;

    return OGS_OK;
}

void nef_sbi_close(void)
{
    ogs_sbi_client_stop_all();
    ogs_sbi_server_stop_all();
}

static bool is_room_for_af(void);

static ogs_sbi_client_t *client_from_uri(const char *uri, bool is_af)
{
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    ogs_sbi_client_t *client = NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;

    if (!ogs_sbi_getaddr_from_uri(&scheme, &fqdn, &fqdn_port,
                &addr, &addr6, (char *)uri) ||
        scheme == OpenAPI_uri_scheme_NULL) {
        ogs_error("Invalid URI [%s]", uri);
        return NULL;
    }

    client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
    if (!client && (!is_af || is_room_for_af())) {
        client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
        if (client) {
            client->http_upgrade = is_af;
            client->is_untrusted = is_af;
        }
    }

    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);

    return client;
}

/*
 * [Implementation-defined] Jaime (UPV): the AFs choose the URIs of the notifications, and the clients for them do not take more than half of
 * those that there are. Another one takes the place of the oldest of an AF that is not in use; without any, the AF is not notified.
 */
static bool is_room_for_af(void)
{
    ogs_sbi_client_t *client = NULL, *idle = NULL;
    int num = 0;

    ogs_list_for_each(&ogs_sbi_self()->client_list, client) {
        if (!client->is_untrusted)
            continue;
        num++;
        /* the one that has given a response keeps its connection until that is handled; an NF may have the same address */
        if (!idle && ogs_list_empty(&client->connection_list) &&
            !OGS_OBJECT_IS_REF(client))
            idle = client;
    }
    if (num < ogs_max(1, (int)ogs_app()->pool.nf / 2))
        return true;
    if (!idle) {
        ogs_error("Too many AFs are notified at the same time");
        return false;
    }
    ogs_sbi_client_remove(idle);
    return true;
}

ogs_sbi_client_t *nef_nf_client(const char *uri)
{
    return client_from_uri(uri, false);
}

/*
 * TS 29.122 V19.8.0 clause 5.2.5.2: “Clause 5.2.2 shall also apply for this HTTP connection with the exception that an SCEF (rather than an SCS/AS) desiring to use HTTP/2 shall use the HTTP upgrade mechanism to negotiate applicable HTTP version.”
 */
ogs_sbi_client_t *nef_af_client(const char *uri)
{
    return client_from_uri(uri, true);
}
