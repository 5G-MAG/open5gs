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
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "sbi-path.h"
#include "nnef-oauth2.h"
#include "nnef-area.h"

void nef_sbi_build_nf_instance(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    nf_instance = ogs_sbi_self()->nf_instance;
    ogs_assert(nf_instance);

    /*
     * Build NF instance information. It will be transmitted to NRF.
     * The APIs of the NEF are reached at {apiRoot}/<apiName>/v1, so the profile lists no NF service (but with a token, below).
     * Basis: 3GPP TS 29.522 V19.7.0, clause 5.26.1.
     */
    ogs_sbi_nf_instance_build_default(nf_instance);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_SCP);
    ogs_sbi_nf_instance_add_allowed_nf_type(nf_instance, OpenAPI_nf_type_AF);

    /*
     * An NEF that requires an access token is the producer of the scope an AF asks the NRF for, which the NRF grants for a service that
     * a producer offers: so it lists the services of its APIs.
     * Basis: 3GPP TS 29.510 V19.8.0, clause 6.1.6.3.11.
     */
    nef_oauth2_build_nf_services(nf_instance);
}

int nef_sbi_open(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    /* Initialize SELF NF instance */
    nf_instance = ogs_sbi_self()->nf_instance;
    ogs_assert(nf_instance);
    ogs_sbi_nf_fsm_init(nf_instance);

    nef_sbi_build_nf_instance();

    /* Initialize NRF NF Instance */
    nf_instance = ogs_sbi_self()->nrf_instance;
    if (nf_instance)
        ogs_sbi_nf_fsm_init(nf_instance);

    /* Setup Subscription-Data: the producers the NEF relays to */
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_SEPP, OpenAPI_service_name_NULL);
    ogs_sbi_subscription_spec_add(
            OpenAPI_nf_type_MBSF, OpenAPI_service_name_NULL);

    /*
     * The MBSTF pulls the file of a group message over HTTP/1.1, which the SBI servers do not speak, so the NEF has a server of its
     * own for it when the delivery of group messages is configured.
     * Basis: 3GPP TS 23.247 V19.3.0, clause 7.5.1.
     */
    if (nef_group_msg_configured()) {
        ogs_sockaddr_t *addr = NULL;

        if (ogs_addaddrinfo(&addr, AF_UNSPEC, nef_self()->group_msg.object_address, nef_self()->group_msg.object_port, 0) !=
                OGS_OK) {
            ogs_error("The address of the object server is not valid [%s]", nef_self()->group_msg.object_address);
            return OGS_ERROR;
        }
        ogs_sbih1_server_add(NULL, OpenAPI_uri_scheme_http, addr, NULL);
        ogs_freeaddrinfo(addr);
    }

    if (ogs_sbi_server_start_all(ogs_sbi_server_handler) != OGS_OK)
        return OGS_ERROR;

    return OGS_OK;
}

void nef_sbi_close(void)
{
    ogs_sbi_client_stop_all();
    ogs_sbi_server_stop_all();
}

bool nef_sbi_send_request(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_xact_t *xact)
{
    ogs_assert(nf_instance);
    ogs_assert(xact);
    return ogs_sbi_send_request_to_nf_instance(nf_instance, xact);
}

/*
 * \p nrf_only sends the discovery to the NRF directly and keeps the answer for the NEF to read, which the discovery by the SCP or the
 * choice of the producer among those the NRF knows would not.
 */
static int discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data),
        nef_res_t *res, ogs_sbi_stream_t *stream, void *data, bool nrf_only)
{
    ogs_sbi_xact_t *xact = NULL;
    int r;

    ogs_assert(service_name);
    ogs_assert(res);
    ogs_assert(build);

    xact = ogs_sbi_xact_add(
            res->id, &res->sbi, service_name, discovery_option,
            (ogs_sbi_build_f)build, res, data);
    if (!xact) {
        ogs_error("nef_sbi_discover_and_send() failed");
        if (stream)
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL,
                    "Cannot discover", NULL, "TARGET_NF_NOT_REACHABLE"));
        return OGS_ERROR;
    }

    /* a request that no AF waits for has no stream */
    if (stream) {
        xact->assoc_stream_id = ogs_sbi_id_from_stream(stream);
        ogs_assert(xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                xact->assoc_stream_id <= OGS_MAX_POOL_ID);
    }

    if (nrf_only) {
        /* the stream closes the transaction when the AF goes away, as ogs_sbi_discover_and_send() arranges */
        if (ogs_sbi_server_attach_xact(xact) != OGS_OK)
            ogs_error("The transaction has not been attached to the stream [xact:%d]", (int)xact->id);
        r = ogs_sbi_discover_only(xact);
    } else {
        r = ogs_sbi_discover_and_send(xact);
    }
    if (r != OGS_OK) {
        ogs_error("nef_sbi_discover_and_send() failed");
        ogs_sbi_xact_remove(xact);
        if (stream)
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL,
                    "Cannot discover", NULL, "TARGET_NF_NOT_REACHABLE"));
        return r;
    }

    return OGS_OK;
}

int nef_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data),
        nef_res_t *res, ogs_sbi_stream_t *stream, void *data)
{
    return discover_and_send(service_name, discovery_option, build, res, stream, data, false);
}

/* Whether the NRF discovery is made by the SCP, whose answer the NEF does not see */
static bool discovery_is_delegated(void)
{
    switch (ogs_sbi_self()->client_delegated_config.nrf.disc) {
    case OGS_SBI_CLIENT_DELEGATED_YES:
        return true;
    case OGS_SBI_CLIENT_DELEGATED_AUTO:
        return NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance) != NULL;
    default:
        return false;
    }
}

/*
 * The NEF determines the MB-SMF by the NRF and judges the service area by the MB-SMF Service Areas the NRF answers with. When the
 * discovery goes through an SCP, or the NEF has no NRF, it cannot see them: the request then goes to the MB-SMF that serves the
 * first TAI of the area.
 * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.2.2.
 */
int nef_sbi_discover_for_area(
        OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data),
        nef_res_t *res, ogs_sbi_stream_t *stream, void *data, const char *area_text)
{
    cJSON *area = NULL;
    ogs_5gs_tai_t tai;

    ogs_assert(res);
    ogs_assert(area_text);

    if (ogs_sbi_self()->nrf_instance && !discovery_is_delegated()) {
        res->area_text = ogs_strdup(area_text);
        ogs_assert(res->area_text);

        return discover_and_send(service_name, discovery_option, build, res, stream, data, true);
    }

    area = cJSON_Parse(area_text);
    if (nef_area_first_tai(area, &tai)) {
        if (!discovery_option) {
            discovery_option = ogs_sbi_discovery_option_new();
            ogs_assert(discovery_option);
            OGS_SBI_FEATURES_SET(discovery_option->requester_features, OGS_SBI_NNRF_DISC_SERVICE_MAP);
        }
        ogs_sbi_discovery_option_set_tai(discovery_option, &tai);
    }
    cJSON_Delete(area);

    return discover_and_send(service_name, discovery_option, build, res, stream, data, false);
}
