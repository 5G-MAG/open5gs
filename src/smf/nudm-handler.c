/*
 * Copyright (C) 2019 by Sukchan Lee <acetcom@gmail.com>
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

#include "nudm-handler.h"
#include "sbi-path.h"
#include "mbs-update.h"
#include "dhcp4-client.h"
#include "smf-sm.h"

/* The PDU session cannot have an IPv4 address: the PDU Session Establishment Reject, no IP addresses available */
static bool reject_no_ip_address(smf_sess_t *sess, ogs_sbi_stream_t *stream)
{
    char *strerror = NULL;
    smf_ue_t *smf_ue = NULL;
    ogs_pkbuf_t *n1smbuf = NULL;

    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    strerror = ogs_msprintf("[%s:%d] No IP addresses available",
            smf_ue->supi, sess->psi);
    ogs_assert(strerror);

    n1smbuf = gsm_build_pdu_session_establishment_reject(sess,
        OGS_5GSM_CAUSE_INSUFFICIENT_RESOURCES_FOR_SPECIFIC_SLICE_AND_DNN);
    ogs_assert(n1smbuf);

    ogs_error("%s", strerror);
    smf_sbi_send_sm_context_create_error(stream,
            OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR,
            OGS_SBI_APP_ERRNO_NULL, strerror, NULL, n1smbuf);
    ogs_free(strerror);

    return false;
}

bool smf_nudm_sdm_set_ue_ip(smf_sess_t *sess, ogs_sbi_stream_t *stream)
{
    int r;
    uint8_t cause_value;

    /* Set UE IP Address to the Default DL PDR */
    cause_value = smf_sess_set_ue_ip(sess);

    if (cause_value == OGS_PFCP_CAUSE_NO_RESOURCES_AVAILABLE)
        return reject_no_ip_address(sess, stream);

    ogs_assert(cause_value == OGS_PFCP_CAUSE_REQUEST_ACCEPTED);

    r = smf_sbi_discover_and_send(OpenAPI_service_name_nudm_sdm, NULL,
            smf_nudm_sdm_build_subscription, sess, stream, 0,
            (char *)OGS_SBI_RESOURCE_NAME_SM_DATA);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);

    return true;
}

/* The exchange with the DHCPv4 server ended: with the address of the lease the PDU session establishment goes on where it
 * stopped, without one it is rejected. The stream of the request of the AMF is still the one to answer. */
static void dhcp4_done(smf_sess_t *sess, int result, void *arg)
{
    ogs_pool_id_t stream_id = OGS_POINTER_TO_UINT(arg);
    ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(stream_id);
    const smf_dhcp4_params_t *params = smf_dhcp4_get_params(sess);
    bool ok;

    if (!stream) {
        ogs_error("STREAM has already been removed [%d]", stream_id);
        smf_dhcp4_sess_end(sess);
        return;
    }
    if (result != OGS_OK || !params) {
        reject_no_ip_address(sess, stream);
        OGS_FSM_TRAN(&sess->sm, smf_gsm_state_exception);
        return;
    }
    /* The address that the DHCPv4 server gave is the address of the PDU session. It is allocated as a static address of the
     * subnet of the DNN. Basis: 3GPP TS 29.561 V19.7.0, clause 10.2.2. */
    sess->session.ue_ip.addr = params->addr;
    ok = smf_nudm_sdm_set_ue_ip(sess, stream);
    if (!ok) {
        /* the PDU session was rejected (no subnet of the DNN for the address, for example): the lease is given back */
        smf_dhcp4_sess_end(sess);
        OGS_FSM_TRAN(&sess->sm, smf_gsm_state_exception);
    } else if (!sess->ipv4) {
        /* an IPv4v6 PDU session of a DNN without an IPv4 subnet goes on with the IPv6 prefix only; the address is not used */
        smf_dhcp4_sess_end(sess);
    }
}

bool smf_nudm_sdm_handle_get(smf_sess_t *sess, ogs_sbi_stream_t *stream,
        ogs_sbi_message_t *recvmsg)
{
    char *strerror = NULL;
    smf_ue_t *smf_ue = NULL;
    ogs_pkbuf_t *n1smbuf = NULL;

    OpenAPI_session_management_subscription_data_t
        *SessionManagementSubscriptionData = NULL;
    OpenAPI_list_t *dnnConfigurationList = NULL;
    OpenAPI_map_t *dnnConfigurationMap = NULL;
    OpenAPI_dnn_configuration_t *dnnConfiguration = NULL;
    OpenAPI_pdu_session_types_t *pduSessionTypeList = NULL;
    OpenAPI_ssc_modes_t *sscModeList = NULL;
    OpenAPI_subscribed_default_qos_t *_5gQoSProfile = NULL;
    OpenAPI_ambr_t *sessionAmbr = NULL;
    OpenAPI_list_t *staticIpAddress = NULL;
    OpenAPI_ip_address_t *ipAddress = NULL;
    OpenAPI_list_t *ipv4FrameRouteList = NULL;
    OpenAPI_list_t *ipv6FrameRouteList = NULL;
    OpenAPI_lnode_t *node = NULL, *node2 = NULL;

    ogs_assert(sess);
    ogs_assert(stream);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(recvmsg);

    if ((!recvmsg->SessionManagementSubscriptionDataList) ||
        (recvmsg->SessionManagementSubscriptionDataList->count == 0))
    {
        strerror = ogs_msprintf("[%s:%d] No SessionManagementSubscriptionDataList",
                smf_ue->supi, sess->psi);
        goto cleanup;
    }

    OpenAPI_list_for_each(recvmsg->SessionManagementSubscriptionDataList, node)
    {
        SessionManagementSubscriptionData = node->data;

        /* currently supported to parse only first element of the array */
        break;
    }
    
    if (!SessionManagementSubscriptionData) {
        strerror = ogs_msprintf("[%s:%d] No SessionManagementSubscriptionData",
                smf_ue->supi, sess->psi);
        goto cleanup;
    }

    OpenAPI_clear_and_free_string_list(sess->internal_group_ids);
    sess->internal_group_ids = NULL;
    OpenAPI_list_for_each(
            SessionManagementSubscriptionData->internal_group_ids, node) {
        if (!sess->internal_group_ids)
            sess->internal_group_ids = OpenAPI_list_create();
        ogs_assert(sess->internal_group_ids);
        OpenAPI_list_add(sess->internal_group_ids, ogs_strdup(node->data));
    }

    dnnConfigurationList =
        SessionManagementSubscriptionData->dnn_configurations;
    if (!dnnConfigurationList) {
        strerror = ogs_msprintf("[%s:%d] No dnnConfigurations",
                smf_ue->supi, sess->psi);
        ogs_assert(strerror);

        n1smbuf = gsm_build_pdu_session_establishment_reject(sess,
            OGS_5GSM_CAUSE_MISSING_OR_UNKNOWN_DNN);
        ogs_assert(n1smbuf);

        ogs_error("%s", strerror);
        smf_sbi_send_sm_context_create_error(stream,
                OGS_SBI_HTTP_STATUS_NOT_FOUND, OGS_SBI_APP_ERRNO_NULL,
                strerror, NULL, n1smbuf);
        ogs_free(strerror);

        return false;
    }

    OpenAPI_list_for_each(dnnConfigurationList, node) {
        dnnConfigurationMap = node->data;
        if (dnnConfigurationMap) {
            if (!dnnConfigurationMap->key) {
                ogs_error("No dnnConfigurationMap->key");
                continue;
            }

            dnnConfiguration = dnnConfigurationMap->value;
            if (!dnnConfiguration) {
                ogs_error("No dnnConfiguration");
                continue;
            }

            pduSessionTypeList = dnnConfiguration->pdu_session_types;
            if (!pduSessionTypeList) {
                ogs_error("No pduSessionTypes");
                continue;
            }

            sscModeList = dnnConfiguration->ssc_modes;
            if (!sscModeList) {
                ogs_error("No sscModes");
                continue;
            }

            sessionAmbr = dnnConfiguration->session_ambr;
            if (!sessionAmbr) {
                ogs_error("No Session-AMBR");
                continue;
            }

            if (sess->session.name &&
                ogs_strcasecmp(sess->session.name,
                    dnnConfigurationMap->key) != 0)
                continue;

            if (sess->ue_session_type) {
                OpenAPI_list_for_each(
                    pduSessionTypeList->allowed_session_types, node2) {
                    if (node2->data) {
                        uint8_t allowed_session_type = (uintptr_t)node2->data;
                        if (sess->ue_session_type == allowed_session_type) {
                            sess->session.session_type =
                                sess->ue_session_type;
                            break;
                        }
                    }
                }

                if (sess->ue_session_type ==
                        pduSessionTypeList->default_session_type) {
                    sess->session.session_type =
                            pduSessionTypeList->default_session_type;
                }
            }

            if (!sess->session.session_type)
                sess->session.session_type =
                    pduSessionTypeList->default_session_type;

            if (sess->ue_ssc_mode) {
                OpenAPI_list_for_each(sscModeList->allowed_ssc_modes, node2) {
                    if (node2->data) {
                        uint8_t allowed_ssc_mode = (uintptr_t)node2->data;
                        if (sess->ue_ssc_mode == allowed_ssc_mode) {
                            sess->session.ssc_mode = sess->ue_ssc_mode;
                            break;
                        }
                    }
                }

                if (sess->ue_ssc_mode == sscModeList->default_ssc_mode) {
                    sess->session.ssc_mode = sess->ue_ssc_mode;
                }
            } else {
                sess->session.ssc_mode = sscModeList->default_ssc_mode;
            }

            if (!sess->session.ssc_mode) {
                ogs_error("SSCMode is not allowed");
                continue;
            }

            sess->session.ambr.uplink =
                ogs_sbi_bitrate_from_string(sessionAmbr->uplink);
            sess->session.ambr.downlink =
                ogs_sbi_bitrate_from_string(sessionAmbr->downlink);

            _5gQoSProfile = dnnConfiguration->_5g_qos_profile;
            if (_5gQoSProfile) {
                sess->session.qos.index = _5gQoSProfile->_5qi;
                sess->session.qos.arp.priority_level =
                    _5gQoSProfile->priority_level;
                if (_5gQoSProfile->arp) {
                    sess->session.qos.arp.priority_level =
                            _5gQoSProfile->arp->priority_level;
                    if (_5gQoSProfile->arp->preempt_cap ==
                            OpenAPI_preemption_capability_MAY_PREEMPT) {
                        sess->session.qos.arp.pre_emption_capability =
                            OGS_5GC_PRE_EMPTION_ENABLED;
                    } else if (_5gQoSProfile->arp->preempt_cap ==
                            OpenAPI_preemption_capability_NOT_PREEMPT) {
                        sess->session.qos.arp.pre_emption_capability =
                            OGS_5GC_PRE_EMPTION_DISABLED;
                    } else {
                        ogs_error("[%s:%d] Invalid ARP preemptCap [%d]",
                                smf_ue->supi, sess->psi,
                                _5gQoSProfile->arp->preempt_cap);
                        continue;
                    }

                    if (_5gQoSProfile->arp->preempt_vuln ==
                            OpenAPI_preemption_vulnerability_PREEMPTABLE) {
                        sess->session.qos.arp.pre_emption_vulnerability =
                            OGS_5GC_PRE_EMPTION_ENABLED;
                    } else if (_5gQoSProfile->arp->preempt_vuln ==
                            OpenAPI_preemption_vulnerability_NOT_PREEMPTABLE) {
                        sess->session.qos.arp.pre_emption_vulnerability =
                            OGS_5GC_PRE_EMPTION_DISABLED;
                    } else {
                        ogs_error("[%s:%d] Invalid ARP preemptVuln [%d]",
                                smf_ue->supi, sess->psi,
                                _5gQoSProfile->arp->preempt_vuln);
                        continue;
                    }
                }
            }

            staticIpAddress = dnnConfiguration->static_ip_address;
            if (staticIpAddress) {
                OpenAPI_list_for_each(staticIpAddress, node2) {
                    if (node2->data) {
                        ipAddress = node2->data;
                        if (ipAddress) {
                            int rv;
                            bool ipv4 = false, ipv6 = false;
                            ogs_ipsubnet_t ipsub4, ipsub6;
                            if (ipAddress->ipv4_addr) {
                                rv = ogs_ipsubnet(&ipsub4,
                                        ipAddress->ipv4_addr, NULL);
                                if (rv == OGS_OK) ipv4 = true;
                            }
                            if (ipAddress->ipv6_addr) {
                                rv = ogs_ipsubnet(&ipsub6,
                                        ipAddress->ipv6_addr, NULL);
                                if (rv == OGS_OK) ipv6 = true;
                            }

                            if (ipv4 && ipv6) {
                                sess->session.ue_ip.addr = ipsub4.sub[0];
                                memcpy(sess->session.ue_ip.addr6,
                                        ipsub6.sub, OGS_IPV6_LEN);
                            } else if (ipv4) {
                                sess->session.ue_ip.addr = ipsub4.sub[0];
                            } else if (ipv6) {
                                memcpy(sess->session.ue_ip.addr6,
                                        ipsub6.sub, OGS_IPV6_LEN);
                            }
                        }
                    }
                }
            }

            ipv4FrameRouteList = dnnConfiguration->ipv4_frame_route_list;
            if (ipv4FrameRouteList) {
                int i;
                for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
                    if (!sess->session.ipv4_framed_routes ||
                        !sess->session.ipv4_framed_routes[i])
                        break;
                    ogs_free(sess->session.ipv4_framed_routes[i]);
                }
                if (!sess->session.ipv4_framed_routes)
                    sess->session.ipv4_framed_routes = ogs_calloc(
                            OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI,
                            sizeof(sess->session.ipv4_framed_routes[0]));
                i = 0;
                OpenAPI_list_for_each(ipv4FrameRouteList, node2) {
                    OpenAPI_frame_route_info_t *route = node2->data;
                    if (i >= OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI) break;
                    if (!route) continue;
                    sess->session.ipv4_framed_routes[i++] = ogs_strdup(route->ipv4_mask);
                }
            }

            ipv6FrameRouteList = dnnConfiguration->ipv6_frame_route_list;
            if (ipv6FrameRouteList) {
                int i;
                for (i = 0; i < OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI; i++) {
                    if (!sess->session.ipv6_framed_routes ||
                        !sess->session.ipv6_framed_routes[i])
                        break;
                    ogs_free(sess->session.ipv6_framed_routes[i]);
                }
                if (!sess->session.ipv6_framed_routes)
                    sess->session.ipv6_framed_routes = ogs_calloc(
                            OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI,
                            sizeof(sess->session.ipv6_framed_routes[0]));
                i = 0;
                OpenAPI_list_for_each(ipv6FrameRouteList, node2) {
                    OpenAPI_frame_route_info_t *route = node2->data;
                    if (i >= OGS_MAX_NUM_OF_FRAMED_ROUTES_IN_PDI) break;
                    if (!route) continue;
                    sess->session.ipv6_framed_routes[i++] = ogs_strdup(route->ipv6_prefix);
                }
            }

            /* Succeeded to get PDU Session */
            if (!sess->session.name)
                sess->session.name = ogs_strdup(dnnConfigurationMap->key);
            ogs_assert(sess->session.name);

            break;
        }
    }

    if (!sess->session.name) {
        strerror = ogs_msprintf("[%s:%d] No DNN", smf_ue->supi, sess->psi);
        ogs_assert(strerror);

        n1smbuf = gsm_build_pdu_session_establishment_reject(sess,
            OGS_5GSM_CAUSE_MISSING_OR_UNKNOWN_DNN_IN_A_SLICE);
        ogs_assert(n1smbuf);

        ogs_error("%s", strerror);
        smf_sbi_send_sm_context_create_error(stream,
                OGS_SBI_HTTP_STATUS_FORBIDDEN,
                OGS_SBI_APP_ERRNO_DNN_DENIED,
                strerror, NULL, n1smbuf);
        ogs_free(strerror);

        return false;
    }

    if (!sess->session.ssc_mode) {
        strerror = ogs_msprintf("[%s:%d] SSCMode is not allowed",
                smf_ue->supi, sess->psi);
        ogs_assert(strerror);

        n1smbuf = gsm_build_pdu_session_establishment_reject(sess,
            OGS_5GSM_CAUSE_NOT_SUPPORTED_SSC_MODE);
        ogs_assert(n1smbuf);

        ogs_error("%s", strerror);
        smf_sbi_send_sm_context_create_error(stream,
                OGS_SBI_HTTP_STATUS_FORBIDDEN,
                OGS_SBI_APP_ERRNO_SSC_DENIED,
                strerror, NULL, n1smbuf);
        ogs_free(strerror);

        return false;
    }

    /* The IPv4 address of a PDU session whose DNN has DHCPv4 servers is the address that an external DHCPv4 server gives; the
     * establishment goes on when the exchange has ended (dhcp4_done). Basis: 3GPP TS 29.561 V19.7.0, clause 10.2.2. */
    if (smf_dhcp4_sess_wants_address(sess)) {
        if (smf_dhcp4_acquire(sess, dhcp4_done,
                    OGS_UINT_TO_POINTER(ogs_sbi_id_from_stream(stream))) == OGS_OK)
            return true;
        return reject_no_ip_address(sess, stream);
    }

    return smf_nudm_sdm_set_ue_ip(sess, stream);

cleanup:
    ogs_assert(strerror);

    ogs_error("%s", strerror);
    ogs_assert(true ==
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            recvmsg, strerror, NULL, NULL));
    ogs_free(strerror);

    return false;
}

bool smf_nudm_sdm_handle_mbs_data(smf_sess_t *sess, ogs_sbi_message_t *recvmsg)
{
    smf_ue_t *smf_ue = NULL;

    ogs_assert(sess);
    ogs_assert(recvmsg);

    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_OK ||
            !recvmsg->MbsSubscriptionData) {
        /* TS 23.247 cl.6.4.2's own on-demand ("after") retry is out of
         * scope for this slice (see mbs-join.h's own comment on
         * smf_ue_mbs_join_authorized() for the full citation) -- a failed
         * or empty fetch here just means that function will see no cached
         * data later and reject any join for this UE, not a fault in this
         * function. */
        ogs_warn("[%s:%d] MBS subscription data fetch failed or empty "
                "(HTTP status [%d]) -- MBS joins for this UE will be "
                "rejected until a fetch succeeds",
                smf_ue->supi, sess->psi, recvmsg->res_status);
        return false;
    }

    if (smf_ue->mbs_subscription_data) {
        OpenAPI_mbs_subscription_data_free(smf_ue->mbs_subscription_data);
        smf_ue->mbs_subscription_data = NULL;
    }

    /* Deep copy: recvmsg (and everything it points to) belongs to the
     * caller and is freed shortly after this function returns -- this
     * SMF has no existing precedent for caching a raw parsed OpenAPI_*
     * response pointer across that free (SM Data/AM Data are consumed
     * and discarded the same way, never stashed), so this slice takes its
     * own copy via the generated _copy() (round-trips through JSON;
     * mirrors the same dst-then-src call convention already used at
     * src/pcf/npcf-handler.c for a similarly cached OpenAPI_* field). */
    smf_ue->mbs_subscription_data = OpenAPI_mbs_subscription_data_copy(
            NULL, recvmsg->MbsSubscriptionData);
    if (!smf_ue->mbs_subscription_data) {
        ogs_error("[%s:%d] OpenAPI_mbs_subscription_data_copy() failed",
                smf_ue->supi, sess->psi);
        smf_ue->mbs_subscription_data_valid = false;
        return false;
    }

    smf_ue->mbs_subscription_data_valid = true;

    ogs_info("[%s:%d] MBS subscription data cached: mbsAllowed=%d, "
            "%d allowed MBS Session ID(s)",
            smf_ue->supi, sess->psi,
            smf_ue->mbs_subscription_data->is_mbs_allowed &&
                smf_ue->mbs_subscription_data->mbs_allowed,
            (int)(smf_ue->mbs_subscription_data->mbs_session_id_list ?
                smf_ue->mbs_subscription_data->mbs_session_id_list->count : 0));

    /* TS 23.247 V18.8.0 clause 7.2.1.2 step 4: the SMF retrieves the data "and subscribes to be notified when this
     * subscription data is modified". Once the data is held. */
    smf_nudm_sdm_subscribe_mbs_data(sess);

    return true;
}

bool smf_nudm_sdm_handle_subscription(smf_sess_t *sess, ogs_sbi_stream_t *stream,
        ogs_sbi_message_t *recvmsg)
{
    int r;
    int rv;
    char *strerror = NULL;
    smf_ue_t *smf_ue;

    ogs_sbi_header_t header;
    ogs_sbi_message_t message;

    bool rc;
    ogs_sbi_client_t *client = NULL;
    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);
    ogs_assert(smf_ue->supi);


    if (!recvmsg->http.location) {
        strerror = ogs_msprintf("[%s] No http.location", smf_ue->supi);
        goto cleanup;
    }

    memset(&header, 0, sizeof(header));
    header.uri = recvmsg->http.location;

    rv = ogs_sbi_parse_header(&message, &header);
    if (rv != OGS_OK) {
        strerror = ogs_msprintf("[%s] Cannot parse http.location [%s]",
            smf_ue->supi, recvmsg->http.location);
        goto cleanup;
    }

    if (!message.h.resource.component[2]) {
        ogs_sbi_header_free(&header);
        strerror = ogs_msprintf("[%s] No Subscription ID [%s]",
            smf_ue->supi, recvmsg->http.location);
        goto cleanup;
    }

    rc = ogs_sbi_getaddr_from_uri(
            &scheme, &fqdn, &fqdn_port, &addr, &addr6, header.uri);
    if (rc == false || scheme == OpenAPI_uri_scheme_NULL) {
        ogs_sbi_header_free(&header);
        strerror = ogs_msprintf("[%s] Invalid URI [%s]",
                smf_ue->supi, header.uri);
        goto cleanup;
    }

    client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
    if (!client) {
        ogs_debug("[%s] ogs_sbi_client_add()", smf_ue->supi);
        client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client) {
            strerror = ogs_msprintf("[%s] ogs_sbi_client_add() failed",
                    smf_ue->supi);

            ogs_sbi_header_free(&header);

            ogs_free(fqdn);
            ogs_freeaddrinfo(addr);
            ogs_freeaddrinfo(addr6);

            goto cleanup;
        }
    }

    OGS_SBI_SETUP_CLIENT(&sess->data_change_subscription, client);

    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);

    UDM_SDM_STORE(sess, header.uri, message.h.resource.component[2]);

    ogs_sbi_header_free(&header);


    /*********************************************************************
     * If NOT Home-Routed Roaming,
     * Send HTTP_STATUS_CREATED(/nsmf-pdusession/v1/sm-context) to the AMF
     *********************************************************************/
    if (!HOME_ROUTED_ROAMING_IN_HSMF(sess)) {
        smf_sbi_send_sm_context_created_data(sess, stream);
        stream = NULL;
    }

    r = smf_sbi_discover_and_send(
            OpenAPI_service_name_npcf_smpolicycontrol, NULL,
            smf_npcf_smpolicycontrol_build_create, sess, stream, 0, NULL);
    ogs_expect(r == OGS_OK);
    ogs_assert(r != OGS_ERROR);

    return true;

cleanup:
    ogs_assert(strerror);

    ogs_error("%s", strerror);
    ogs_assert(true ==
        ogs_sbi_server_send_error(stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
            recvmsg, strerror, NULL, NULL));
    ogs_free(strerror);

    return false;
}

void smf_nudm_sdm_subscribe_mbs_data(smf_sess_t *sess)
{
    int r;
    smf_ue_t *smf_ue = NULL;

    ogs_assert(sess);
    smf_ue = smf_ue_find_by_id(sess->smf_ue_id);
    ogs_assert(smf_ue);

    /* One subscription for the UE, whatever the number of its PDU sessions: a second one would send each change twice, and
     * a change that adds to a list would be applied twice. */
    if (smf_ue->mbs_data_subscription.pending ||
            smf_ue->mbs_data_subscription.id)
        return;

    smf_ue->mbs_data_subscription.pending = true;

    /* Bound to no stream, like the fetch (see gsm_handle_pdu_session_establishment_request(), src/smf/gsm-handler.c). A
     * failure to send is logged and leaves the PDU session and the cached data as they are: no assert. */
    r = smf_sbi_discover_and_send(OpenAPI_service_name_nudm_sdm, NULL,
            smf_nudm_sdm_build_mbs_data_subscription, sess, NULL,
            SMF_SDM_STATE_MBS_SUBSCRIBE, NULL);
    if (r != OGS_OK) {
        smf_ue->mbs_data_subscription.pending = false;
        ogs_warn("[%s:%d] Nudm_SDM_Subscribe of the MBS subscription data "
                "not sent -- a change of the data will not be notified",
                smf_ue->supi, sess->psi);
    }
}

bool smf_nudm_sdm_handle_mbs_data_subscription(ogs_sbi_message_t *recvmsg)
{
    int rv;
    smf_ue_t *smf_ue = NULL;
    char *supi = NULL;

    ogs_sbi_header_t header;
    ogs_sbi_message_t message;

    OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
    char *fqdn = NULL;
    uint16_t fqdn_port = 0;
    ogs_sockaddr_t *addr = NULL, *addr6 = NULL;
    ogs_sbi_client_t *client = NULL;
    bool rc = false;

    ogs_assert(recvmsg);

    /* The UE is named by the URI of the request, not by the PDU session whose transaction carried it: the session may be
     * gone, the UE not. */
    supi = recvmsg->h.resource.component[0];
    if (supi)
        smf_ue = smf_ue_find_by_supi(supi);
    if (smf_ue)
        smf_ue->mbs_data_subscription.pending = false;

    if (recvmsg->res_status != OGS_SBI_HTTP_STATUS_CREATED ||
            !recvmsg->http.location) {
        /* TS 29.503 V19.7.0 clause 5.2.2.3.2 step 2: "201 Created" on success, with the URI of the subscription in the
         * Location header; "404 Not Found" without data of the UE, "501 Not Implemented" for a resource that cannot be
         * monitored. The PDU session and the cached data are not touched: the SMF holds the data it fetched and is not told
         * of a change. The text names no policy for the SMF for a failed subscribe. */
        ogs_warn("[%s] Nudm_SDM_Subscribe of the MBS subscription data failed "
                "(HTTP status [%d]) -- a change of the data will not be "
                "notified", supi ? supi : "", recvmsg->res_status);
        return false;
    }

    memset(&header, 0, sizeof(header));
    header.uri = recvmsg->http.location;

    rv = ogs_sbi_parse_header(&message, &header);
    if (rv != OGS_OK) {
        ogs_error("[%s] Cannot parse http.location [%s]",
                supi ? supi : "", recvmsg->http.location);
        ogs_sbi_header_free(&header);
        return false;
    }

    if (!message.h.resource.component[2]) {
        ogs_error("[%s] No Subscription ID [%s]",
                supi ? supi : "", recvmsg->http.location);
        goto done;
    }

    rc = ogs_sbi_getaddr_from_uri(
            &scheme, &fqdn, &fqdn_port, &addr, &addr6, header.uri);
    if (rc == false || scheme == OpenAPI_uri_scheme_NULL) {
        ogs_error("[%s] Invalid URI [%s]", supi ? supi : "", header.uri);
        if (rc == true) {
            ogs_free(fqdn);
            ogs_freeaddrinfo(addr);
            ogs_freeaddrinfo(addr6);
        }
        rc = false;
        goto done;
    }

    client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
    if (!client) {
        client = ogs_sbi_client_add(scheme, fqdn, fqdn_port, addr, addr6);
        if (!client) {
            ogs_error("[%s] ogs_sbi_client_add() failed", supi ? supi : "");
            ogs_free(fqdn);
            ogs_freeaddrinfo(addr);
            ogs_freeaddrinfo(addr6);
            rc = false;
            goto done;
        }
    }

    ogs_free(fqdn);
    ogs_freeaddrinfo(addr);
    ogs_freeaddrinfo(addr6);

    if (!smf_ue) {
        /* The last PDU session of the UE went while the request was out: nothing is left to hold the subscription, so it is
         * removed at once. */
        ogs_info("[%s] MBS subscription data subscription [%s] answered after "
                "the UE was removed -- removing it", supi ? supi : "",
                message.h.resource.component[2]);
        smf_sbi_send_mbs_data_unsubscribe(client, header.uri);
        rc = true;
        goto done;
    }

    if (smf_ue->mbs_data_subscription.resource_uri)
        ogs_free(smf_ue->mbs_data_subscription.resource_uri);
    if (smf_ue->mbs_data_subscription.id)
        ogs_free(smf_ue->mbs_data_subscription.id);
    smf_ue->mbs_data_subscription.resource_uri = ogs_strdup(header.uri);
    smf_ue->mbs_data_subscription.id =
        ogs_strdup(message.h.resource.component[2]);
    ogs_assert(smf_ue->mbs_data_subscription.resource_uri);
    ogs_assert(smf_ue->mbs_data_subscription.id);
    OGS_SBI_SETUP_CLIENT(&smf_ue->mbs_data_subscription, client);

    ogs_info("[%s] MBS subscription data subscription [%s] made at the UDM",
            smf_ue->supi, smf_ue->mbs_data_subscription.id);
    rc = true;

done:
    ogs_sbi_header_free(&header);
    return rc;
}

bool smf_nudm_sdm_unsubscribe_mbs_data(smf_ue_t *smf_ue)
{
    bool rc;

    ogs_assert(smf_ue);

    /* A request still out has no Location yet: its answer finds no UE and removes the subscription itself
     * (smf_nudm_sdm_handle_mbs_data_subscription()). */
    if (!smf_ue->mbs_data_subscription.id ||
            !smf_ue->mbs_data_subscription.resource_uri ||
            !smf_ue->mbs_data_subscription.client)
        return false;

    ogs_info("[%s] Removing the MBS subscription data subscription [%s]",
            smf_ue->supi, smf_ue->mbs_data_subscription.id);
    rc = smf_sbi_send_mbs_data_unsubscribe(
            smf_ue->mbs_data_subscription.client,
            smf_ue->mbs_data_subscription.resource_uri);

    ogs_free(smf_ue->mbs_data_subscription.resource_uri);
    smf_ue->mbs_data_subscription.resource_uri = NULL;
    ogs_free(smf_ue->mbs_data_subscription.id);
    smf_ue->mbs_data_subscription.id = NULL;

    return rc;
}

/*
 * Applies the changes of a notification to the representation of the cached MBS subscription data.
 *
 * TS 29.571 V19.8.0 clause 5.2.3.3 gives the operations (ADD, MOVE, REMOVE, REPLACE) in the terms of JSON patch;
 * ogs_sbi_json_patch_apply() does them for a path inside the document. The path "" is the whole resource, clause 5.2.4.8:
 * "when the attribute "path" takes value "" and attribute "op" takes values "ADD" or "REMOVE", this shall be interpreted as
 * the creation or deletion respectively of the resource to which this "ChangeItem" refers to." A REPLACE of the whole
 * resource is the new representation too. A deleted resource leaves a representation with no attribute: the UE is not
 * allowed (mbsAllowed absent), the same as a fetched body without it (see smf_ue_t).
 *
 * Returns the new data, or NULL if a change cannot be applied (the cached data is then not touched).
 */
static OpenAPI_mbs_subscription_data_t *mbs_data_apply_changes(
        smf_ue_t *smf_ue, OpenAPI_list_t *changes)
{
    OpenAPI_lnode_t *node = NULL;
    OpenAPI_mbs_subscription_data_t *data = NULL;
    cJSON *doc = NULL;
    const char *err = NULL;

    if (smf_ue->mbs_subscription_data_valid && smf_ue->mbs_subscription_data)
        doc = OpenAPI_mbs_subscription_data_convertToJSON(
                smf_ue->mbs_subscription_data);

    OpenAPI_list_for_each(changes, node) {
        OpenAPI_change_item_t *change = node->data;
        OpenAPI_patch_item_t patch_item;
        OpenAPI_list_t *patch_items = NULL;

        if (!change || !change->path) {
            err = "a change has no path";
            break;
        }

        if (strlen(change->path) == 0) {
            if (change->op == OpenAPI_change_type_ADD ||
                    change->op == OpenAPI_change_type_REPLACE) {
                if (change->is_new_value_null || !change->new_value ||
                        !cJSON_IsObject(change->new_value->json)) {
                    err = "the new value of the resource is not an object";
                    break;
                }
                if (doc)
                    cJSON_Delete(doc);
                doc = cJSON_Duplicate(change->new_value->json, 1);
            } else if (change->op == OpenAPI_change_type__REMOVE) {
                if (doc)
                    cJSON_Delete(doc);
                doc = cJSON_CreateObject();
            } else {
                err = "a whole resource cannot be moved";
                break;
            }
            continue;
        }

        if (!doc) {
            err = "no data to change";
            break;
        }

        memset(&patch_item, 0, sizeof(patch_item));
        switch (change->op) {
        case OpenAPI_change_type_ADD:
            patch_item.op = OpenAPI_patch_operation_add;
            break;
        case OpenAPI_change_type_MOVE:
            patch_item.op = OpenAPI_patch_operation_move;
            break;
        case OpenAPI_change_type__REMOVE:
            patch_item.op = OpenAPI_patch_operation__remove;
            break;
        case OpenAPI_change_type_REPLACE:
            patch_item.op = OpenAPI_patch_operation_replace;
            break;
        default:
            err = "a change has no known operation";
            break;
        }
        if (err)
            break;
        patch_item.path = change->path;
        patch_item.from = change->from;
        patch_item.is_value_null = change->is_new_value_null;
        patch_item.value = change->new_value;

        patch_items = OpenAPI_list_create();
        ogs_assert(patch_items);
        OpenAPI_list_add(patch_items, &patch_item);
        err = ogs_sbi_json_patch_apply(doc, patch_items);
        OpenAPI_list_free(patch_items);
        if (err)
            break;
    }

    if (err) {
        ogs_error("[%s] MBS subscription data: %s", smf_ue->supi, err);
    } else if (doc) {
        if (cJSON_IsObject(doc)) {
            /* Through text, as a body is read: the generated parser reads the value of a boolean from valueint, which
             * cJSON_CreateBool() (the generated converter) does not set. */
            char *text = cJSON_PrintUnformatted(doc);
            cJSON *reparsed = text ? cJSON_Parse(text) : NULL;

            if (reparsed)
                data = OpenAPI_mbs_subscription_data_parseFromJSON(reparsed);
            else
                ogs_error("[%s] MBS subscription data: the result cannot be "
                        "read back", smf_ue->supi);
            if (reparsed)
                cJSON_Delete(reparsed);
            if (text)
                cJSON_free(text);
        } else {
            ogs_error("[%s] MBS subscription data: the result is not an "
                    "object", smf_ue->supi);
        }
    }

    if (doc)
        cJSON_Delete(doc);

    return data;
}

int smf_nudm_sdm_handle_mbs_data_change(smf_ue_t *smf_ue,
        const char *subscription_id, OpenAPI_notify_item_t *item)
{
    OpenAPI_mbs_subscription_data_t *data = NULL;
    smf_sess_t *sess = NULL;
    int r;

    ogs_assert(smf_ue);
    ogs_assert(item);

    /* TS 29.503 V19.7.0 table 6.1.5.2-3, 404: "It is used when no corresponding context exists." No subscription is held
     * (nor asked for) for the UE, or the notification names another one: "subscriptionId ... may be used by the consumer of
     * the UDM to correlate the received notification with the active subscription." */
    if (!smf_ue->mbs_data_subscription.pending &&
            !smf_ue->mbs_data_subscription.id) {
        ogs_error("[%s] MBS subscription data changed, but the UE has no "
                "subscription", smf_ue->supi);
        return OGS_SBI_HTTP_STATUS_NOT_FOUND;
    }
    if (subscription_id && smf_ue->mbs_data_subscription.id &&
            strcmp(subscription_id, smf_ue->mbs_data_subscription.id) != 0) {
        ogs_error("[%s] MBS subscription data changed for subscription [%s], "
                "not [%s]", smf_ue->supi, subscription_id,
                smf_ue->mbs_data_subscription.id);
        return OGS_SBI_HTTP_STATUS_NOT_FOUND;
    }

    /* TS 23.502 V19.9.0 clause 4.5.2: "Then the SMF modifies the session management subscriber data in the UE SM context." The
     * effect on a UE that has joined is not given for the MBS subscription data (the "appropriate action" of the clause is
     * "e.g."): none is taken; a later join is decided on the changed data. */
    data = mbs_data_apply_changes(smf_ue, item->changes);
    if (data) {
        if (smf_ue->mbs_subscription_data)
            OpenAPI_mbs_subscription_data_free(smf_ue->mbs_subscription_data);
        smf_ue->mbs_subscription_data = data;
        smf_ue->mbs_subscription_data_valid = true;

        ogs_info("[%s] MBS subscription data changed by notification: "
                "mbsAllowed=%d, %d allowed MBS Session ID(s)",
                smf_ue->supi,
                data->is_mbs_allowed && data->mbs_allowed,
                (int)(data->mbs_session_id_list ?
                    data->mbs_session_id_list->count : 0));
        return OGS_SBI_HTTP_STATUS_NO_CONTENT;
    }

    /* The cached data is not the one the changes were made for. TS 29.503 V19.7.0 clause 5.2.2.5.2, NOTE 1: "it can re-sync by
     * using the Nudm_SDM_Get service operation". Until the answer comes the UE has no data (every join is rejected) rather
     * than data that is known to be out of date. The notification itself was received: 204. */
    ogs_warn("[%s] MBS subscription data change not applicable -- fetching "
            "the data again", smf_ue->supi);
    if (smf_ue->mbs_subscription_data) {
        OpenAPI_mbs_subscription_data_free(smf_ue->mbs_subscription_data);
        smf_ue->mbs_subscription_data = NULL;
    }
    smf_ue->mbs_subscription_data_valid = false;

    sess = ogs_list_first(&smf_ue->sess_list);
    if (!sess) {
        ogs_warn("[%s] No PDU session to fetch the MBS subscription data "
                "for", smf_ue->supi);
        return OGS_SBI_HTTP_STATUS_NO_CONTENT;
    }
    r = smf_sbi_discover_and_send(OpenAPI_service_name_nudm_sdm, NULL,
            smf_nudm_sdm_build_get, sess, NULL, 0,
            (char *)OGS_SBI_RESOURCE_NAME_5MBS_DATA);
    if (r != OGS_OK)
        ogs_warn("[%s:%d] Nudm_SDM_Get of the MBS subscription data not sent",
                smf_ue->supi, sess->psi);

    return OGS_SBI_HTTP_STATUS_NO_CONTENT;
}
