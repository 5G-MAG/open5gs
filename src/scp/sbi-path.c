/*
 * Copyright (C) 2019-2024 by Sukchan Lee <acetcom@gmail.com>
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
#include "access-token.h"

static int request_handler(ogs_sbi_request_t *request, void *data);
static int response_handler(
        int status, ogs_sbi_response_t *response, void *data);
static int nf_discover_handler(
        int status, ogs_sbi_response_t *response, void *data);
static int sepp_discover_handler(
        int status, ogs_sbi_response_t *response, void *data);

static bool send_discover(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        scp_assoc_t *assoc);

static bool send_request(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, bool do_not_remove_custom_header,
        scp_assoc_t *assoc);

/* send_request() to the producer that the SCP has selected, with an access token if it is needed */
static bool send_authorized(
        ogs_sbi_client_t *client, ogs_sbi_client_t *nrf_client,
        ogs_sbi_request_t *request, scp_assoc_t *assoc);

/* Looks for another producer when the one of the request is not available. Returns false when none can be asked for. */
static bool reselect(scp_assoc_t *assoc);
static bool is_of_nf_set(const OpenAPI_nf_profile_t *NFProfile, const scp_assoc_t *assoc);

static void copy_request(
        ogs_sbi_request_t *target, ogs_sbi_request_t *source,
        bool do_not_remove_custom_header, bool is_for_target_nf);

int scp_sbi_open(void)
{
    ogs_sbi_nf_instance_t *nf_instance = NULL, *nrf_instance = NULL;
    ogs_sbi_client_t *nrf_client = NULL, *next_scp = NULL;

    /* Initialize SELF NF instance */
    nf_instance = ogs_sbi_self()->nf_instance;
    ogs_assert(nf_instance);
    ogs_sbi_nf_fsm_init(nf_instance);

    /* Build NF instance information. It will be transmitted to NRF. */
    ogs_sbi_nf_instance_build_default(nf_instance);

    /*
     * If the SCP is running in Model D,
     * it can send NFRegister/NFStatusSubscribe messages to the NRF.
     */
    nrf_instance = ogs_sbi_self()->nrf_instance;
    nrf_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance);

    if (nrf_client) {

        /* Initialize NRF NF Instance */
        if (nrf_instance)
            ogs_sbi_nf_fsm_init(nrf_instance);
    }

    /* Check if Next-SCP's client */
    if (ogs_sbi_self()->client_delegated_config.scp.next ==
            OGS_SBI_CLIENT_DELEGATED_AUTO) {
        next_scp = NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);
    } else if (ogs_sbi_self()->client_delegated_config.scp.next ==
            OGS_SBI_CLIENT_DELEGATED_YES) {
        next_scp = NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);
        ogs_assert(next_scp);
    }

    /* If the SCP has an NRF client and does not delegate to Next-SCP */
    if (nrf_client && !next_scp) {

        /* Setup Subscription-Data */
        ogs_sbi_subscription_spec_add(
                OpenAPI_nf_type_SEPP, OpenAPI_service_name_NULL);
        ogs_sbi_subscription_spec_add(
                OpenAPI_nf_type_AMF, OpenAPI_service_name_NULL);
        ogs_sbi_subscription_spec_add(
                OpenAPI_nf_type_AUSF, OpenAPI_service_name_NULL);
        ogs_sbi_subscription_spec_add(
                OpenAPI_nf_type_BSF, OpenAPI_service_name_NULL);
        ogs_sbi_subscription_spec_add(
                OpenAPI_nf_type_NSSF, OpenAPI_service_name_NULL);
        ogs_sbi_subscription_spec_add(
                OpenAPI_nf_type_PCF, OpenAPI_service_name_NULL);
        ogs_sbi_subscription_spec_add(
                OpenAPI_nf_type_SMF, OpenAPI_service_name_NULL);
        ogs_sbi_subscription_spec_add(
                OpenAPI_nf_type_UDM, OpenAPI_service_name_NULL);
        ogs_sbi_subscription_spec_add(
                OpenAPI_nf_type_UDR, OpenAPI_service_name_NULL);
    }

    if (ogs_sbi_server_start_all(request_handler) != OGS_OK)
        return OGS_ERROR;

    return OGS_OK;
}

void scp_sbi_close(void)
{
    ogs_sbi_client_stop_all();
    ogs_sbi_server_stop_all();
}

/* Via is a list of "<protocol> <received-by>" */
static bool is_loop(const ogs_sbi_request_t *request)
{
    const char *via = ogs_sbi_header_find(request->http.headers, OGS_SBI_VIA);
    char *identity = ogs_sbi_server_identity();
    size_t len = strlen(identity);
    bool found = false;

    while (via && *via && !found) {
        size_t n = strcspn(via, ",");
        const char *by = NULL;

        while (n && (*via == ' ' || *via == '\t')) {
            via++;
            n--;
        }
        by = memchr(via, ' ', n);
        if (by) {
            by += strspn(by, " ");
            found = via + n >= by + len &&
                !ogs_strncasecmp(by, identity, len) &&
                strchr(" ,", by[len]);
        }
        via += n;
        if (*via)
            via++;
    }
    ogs_free(identity);
    return found;
}

/* TS 29.500 V19.7.1 clause 5.2.2.2: this SCP, after the ones that are already there */
static void add_via(ogs_hash_t *headers)
{
    const char *old = ogs_sbi_header_find(headers, OGS_SBI_VIA);
    char *identity = ogs_sbi_server_identity();
    char *via = ogs_msprintf("%s%s2.0 %s",
            old ? old : "", old ? ", " : "", identity);

    ogs_assert(via);
    ogs_sbi_header_replace(headers, OGS_SBI_VIA, via);
    ogs_free(via);
    ogs_free(identity);
}

/*
 * TS 29.510 V19.8.0 clause 5.3.2.2.1: “the SCP shall check the authorization parameters of the complete profiles to ascertain that the requesting NFs are authorized to access the related NF services”
 *
 * The NRF is asked if it is not known, or to refuse it.
 */
static bool is_known_to_be_allowed(ogs_sbi_nf_instance_t *nf_instance,
        OpenAPI_service_name_e service_name,
        OpenAPI_nf_type_e requester_nf_type)
{
    ogs_sbi_nf_service_t *nf_service = NULL;
    bool is_found = false;

    if (!nf_instance->is_complete ||
        !ogs_sbi_nf_instance_is_allowed_nf_type(
                nf_instance, requester_nf_type))
        return false;
    /* Any of the instances of the service can be selected */
    ogs_list_for_each(&nf_instance->nf_service_list, nf_service) {
        if (nf_service->name != service_name)
            continue;
        if (!ogs_sbi_nf_service_is_allowed_nf_type(
                    nf_service, requester_nf_type))
            return false;
        is_found = true;
    }
    return is_found;
}

static int request_handler(ogs_sbi_request_t *request, void *data)
{
    int rv;
    ogs_hash_index_t *hi;
    ogs_sbi_client_t *client = NULL, *nrf_client = NULL, *next_scp = NULL;
    ogs_sbi_client_t *sepp_client = NULL;
    ogs_sbi_stream_t *stream = NULL;
    ogs_pool_id_t stream_id = OGS_INVALID_POOL_ID;

    OpenAPI_nf_type_e target_nf_type = OpenAPI_nf_type_NULL;
    OpenAPI_nf_type_e requester_nf_type = OpenAPI_nf_type_NULL;
    ogs_sbi_discovery_option_t *discovery_option = NULL;
    OpenAPI_service_name_e service_name = OpenAPI_service_name_NULL;
    bool discovery_presence = false;
    bool mbs_param_is_valid = false;

    scp_assoc_t *assoc = NULL;
    ogs_sbi_nf_instance_t *nf_instance = NULL;

    struct {
        char *target_apiroot;
        char *callback;
        char *nrf_uri;
    } headers = {
        NULL, NULL, NULL
    };

    scp_event_t *e = NULL;

    ogs_assert(request);
    ogs_assert(request->h.uri);

    stream_id = OGS_POINTER_TO_UINT(data);
    ogs_assert(stream_id >= OGS_MIN_POOL_ID &&
            stream_id <= OGS_MAX_POOL_ID);

    stream = ogs_sbi_stream_find_by_id(stream_id);
    if (!stream) {
        ogs_error("STREAM has already been removed [%d]", stream_id);
        return OGS_ERROR;
    }

    /*
     * TS 29.500 V19.7.1 clause 6.10.10.3: “If present, the SCP shall reject
     * the request with the HTTP status code "400 Bad Request" and the protocol
     * error "MSG_LOOP_DETECTED".”
     */
    if (is_loop(request)) {
        ogs_error("[%s] Loop", request->h.uri);
        ogs_expect(true == ogs_sbi_server_send_error(stream,
                OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
                "The request has already been here", NULL,
                "MSG_LOOP_DETECTED"));
        return OGS_OK;
    }

    if (!scp_access_token_check_consumer(request, stream))
        return OGS_OK;

    /* SCP Context */
    assoc = scp_assoc_add(stream_id);
    if (!assoc) {
        ogs_error("scp_assoc_add() failed");
        return OGS_ERROR;
    }

    /* Next-SCP client */
    if (ogs_sbi_self()->client_delegated_config.scp.next ==
            OGS_SBI_CLIENT_DELEGATED_AUTO) {
        next_scp = NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);
    } else if (ogs_sbi_self()->client_delegated_config.scp.next ==
            OGS_SBI_CLIENT_DELEGATED_YES) {
        next_scp = NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance);
        ogs_assert(next_scp);
    }

    /* NRF client */
    nrf_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance);

    /* Discovery Option */
    discovery_option = assoc->discovery_option;
    ogs_assert(discovery_option);

    /* Extract HTTP Header */
    for (hi = ogs_hash_first(request->http.headers);
            hi; hi = ogs_hash_next(hi)) {
        char *key = (char *)ogs_hash_this_key(hi);
        char *val = ogs_hash_this_val(hi);

        if (!key || !val) {
            ogs_error("No Key[%s] Value[%s]", key, val);
            continue;
        }

        /*
         * <RFC 2616>
         *  Each header field consists of a name followed by a colon (":")
         *  and the field value. Field names are case-insensitive.
         */
        if (!strcasecmp(key, OGS_SBI_USER_AGENT)) {
            /*
             * TS29.500
             * 5.2 HTTP/2 Protocol
             * 5.2.2.2 Mandatory to support HTTP standard headers
             *
             * Table 5.2.2.2-1
             * Mandatory to support HTTP request standard headers
             *
             * Name: User-Agent
             * Reference: IETF RFC 7231 [11]
             * Description:
             * This header shall be mainly used to identify the NF type of the
             * HTTP/2 client. This header should be included in every HTTP/2
             * request sent over any SBI; This header shall be included in
             * every HTTP/2 request sent using indirect communication when
             * target NF (re-)selection is to be performed at SCP.
             *
             * For Indirect communications, the User-Agent header in a
             * request that is:
             *  - forwarded by the SCP (with or without delegated
             *    discovery) shall identify the NF type of the original NF
             *    that issued the request (i.e. the SCP shall forward the
             *    header received in the incoming request);
             *  - originated by the SCP towards the NRF (e.g. NF Discovery or
             *    Access Token Request) shall identify the SCP.
             *
             * The pattern of the content should start with the value of NF type
             * (e.g. "UDM", see NOTE 1) or "SCP" (for a request originated by
             * an SCP) and followed by a "-" and any other specific information
             * if needed afterwards.
             */
            char *v = ogs_strndup(val, strcspn(val, "-"));

            ogs_assert(v);
            requester_nf_type = OpenAPI_nf_type_FromString(v);
            ogs_free(v);
        } else if (!strcasecmp(key, OGS_SBI_CUSTOM_TARGET_APIROOT)) {
            headers.target_apiroot = val;
        } else if (!strcasecmp(key, OGS_SBI_CUSTOM_CALLBACK)) {
            headers.callback = val;
        } else if (!strcasecmp(key, OGS_SBI_CUSTOM_NRF_URI)) {
            headers.nrf_uri = val;
        } else if (!strcasecmp(key, OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_TYPE)) {
            if (val) target_nf_type = OpenAPI_nf_type_FromString(val);
        } else if (!strcasecmp(key,
                    OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_TYPE)) {
            ogs_warn("Use User-Agent instead of Discovery-requester-nf-type");
        } else if (!strcasecmp(key,
                    OGS_SBI_CUSTOM_DISCOVERY_TARGET_NF_INSTANCE_ID)) {
            ogs_sbi_discovery_option_set_target_nf_instance_id(
                    discovery_option, val);
        } else if (!strcasecmp(key,
                    OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_NF_INSTANCE_ID)) {
            ogs_sbi_discovery_option_set_requester_nf_instance_id(
                    discovery_option, val);
        } else if (!strcasecmp(key, OGS_SBI_CUSTOM_DISCOVERY_SERVICE_NAMES)) {
            if (val) {
                if (ogs_sbi_discovery_option_parse_service_names(
                            discovery_option, val) != OGS_OK) {
                    ogs_error("Invalid service-names [%s]", val);
                    scp_assoc_remove(assoc);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
                            "Invalid service-names", val, NULL));
                    return OGS_OK;
                }
            }

            /*
             * So, we'll use the first item in service-names list.
             *
             * TS29.500
             * 6.10 Support of Indirect Communication
             * 6.10.3 NF Discovery and Selection for indirect communication
             *        with Delegated Discovery
             * 6.10.3.2 Conveyance of NF Discovery Factors
             *
             * If the NF service consumer includes more than one service name
             * in the 3gpp-Sbi-Discovery-service-names header, the service name
             * corresponding to the service request shall be listed
             * as the first service name in the header.
             *
             * NOTE 3: The SCP can assume that the service request corresponds
             * to the first service name in the header.
             */
            if (discovery_option->num_of_service_names) {
                service_name = discovery_option->service_names[0];
            }
        } else if (!strcasecmp(key, OGS_SBI_CUSTOM_DISCOVERY_SNSSAIS)) {
            if (val) {
                if (ogs_sbi_discovery_option_parse_snssais(
                            discovery_option, val) != OGS_OK) {
                    ogs_error("Invalid snssais [%s]", val);
                    scp_assoc_remove(assoc);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
                            "Invalid snssais", val, NULL));
                    return OGS_OK;
                }
            }
        } else if (!strcasecmp(key, OGS_SBI_CUSTOM_DISCOVERY_GUAMI)) {
            if (val) {
                if (ogs_sbi_discovery_option_parse_guami(
                            discovery_option, val) != OGS_OK) {
                    ogs_error("Invalid guami [%s]", val);
                    scp_assoc_remove(assoc);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
                            "Invalid guami", val, NULL));
                    return OGS_OK;
                }
            }
        } else if (!strcasecmp(key, OGS_SBI_CUSTOM_DISCOVERY_DNN)) {
            ogs_sbi_discovery_option_set_dnn(discovery_option, val);
        } else if (!strcasecmp(key, OGS_SBI_CUSTOM_DISCOVERY_TAI)) {
            if (val) {
                if (ogs_sbi_discovery_option_parse_tai(
                            discovery_option, val) != OGS_OK) {
                    ogs_error("Invalid tai [%s]", val);
                    scp_assoc_remove(assoc);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
                            "Invalid tai", val, NULL));
                    return OGS_OK;
                }
            }
        } else if (!strcasecmp(key, OGS_SBI_CUSTOM_DISCOVERY_TARGET_PLMN_LIST)) {
            if (val) {
                int n = ogs_sbi_discovery_option_parse_plmn_list(
                            discovery_option->target_plmn_list, val);
                if (n < 0) {
                    ogs_error("Invalid target-plmn-list [%s]", val);
                    scp_assoc_remove(assoc);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
                            "Invalid target-plmn-list", val, NULL));
                    return OGS_OK;
                }
                discovery_option->num_of_target_plmn_list = n;
            }
        } else if (!strcasecmp(key, OGS_SBI_CUSTOM_DISCOVERY_HNRF_URI)) {
            ogs_sbi_discovery_option_set_hnrf_uri(discovery_option, val);
        } else if (!strcasecmp(key,
                    OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_PLMN_LIST)) {
            if (val) {
                int n = ogs_sbi_discovery_option_parse_plmn_list(
                            discovery_option->requester_plmn_list, val);
                if (n < 0) {
                    ogs_error("Invalid requester-plmn-list [%s]", val);
                    scp_assoc_remove(assoc);
                    ogs_assert(true ==
                        ogs_sbi_server_send_error(stream,
                            OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
                            "Invalid requester-plmn-list", val, NULL));
                    return OGS_OK;
                }
                discovery_option->num_of_requester_plmn_list = n;
            }
        } else if (!strcasecmp(key,
                    OGS_SBI_CUSTOM_DISCOVERY_REQUESTER_FEATURES)) {
            if (val)
                discovery_option->requester_features =
                    ogs_uint64_from_string_hexadecimal(val);
        } else if (!strncasecmp(key, OGS_SBI_CUSTOM_DISCOVERY_COMMON,
                    strlen(OGS_SBI_CUSTOM_DISCOVERY_COMMON)) &&
                (ogs_sbi_discovery_option_parse_mbs_param(discovery_option,
                    key + strlen(OGS_SBI_CUSTOM_DISCOVERY_COMMON), val,
                    &mbs_param_is_valid) ||
                 ogs_sbi_discovery_option_parse_more_param(discovery_option,
                    key + strlen(OGS_SBI_CUSTOM_DISCOVERY_COMMON), val,
                    &mbs_param_is_valid))) {
            if (!mbs_param_is_valid) {
                ogs_error("Invalid %s [%s]", key, val);
                scp_assoc_remove(assoc);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
                        "Invalid discovery header", key, NULL));
                return OGS_OK;
            }
        } else if (!strncasecmp(key, OGS_SBI_CUSTOM_DISCOVERY_COMMON,
                    strlen(OGS_SBI_CUSTOM_DISCOVERY_COMMON))) {
            ogs_sbi_discovery_option_add_other_param(discovery_option,
                    key + strlen(OGS_SBI_CUSTOM_DISCOVERY_COMMON), val);
        } else {
            /* ':scheme' and ':authority' will be automatically filled in later */
        }
    }

    /* Check if Discovery Parameter and Option */
    discovery_presence = false;

    if (!requester_nf_type) {
        ogs_error("[%s] No User-Agent", request->h.uri);

        scp_assoc_remove(assoc);
        return OGS_ERROR;
    }

    if (target_nf_type || service_name) {
        if (!target_nf_type || !service_name) {
            ogs_error("[%s] No Mandatory Discovery [%d:%d]",
                request->h.uri, target_nf_type, service_name);

            scp_assoc_remove(assoc);
            return OGS_ERROR;
        }

        if (target_nf_type == OpenAPI_nf_type_NRF)
            client = NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance);
        else {
            if (discovery_option && discovery_option->target_nf_instance_id) {
                nf_instance = ogs_sbi_nf_instance_find(
                        discovery_option->target_nf_instance_id);
                /* The consumer has already selected the one of the apiRoot */
                if (nf_instance && (headers.target_apiroot ||
                        is_known_to_be_allowed(nf_instance,
                            service_name, requester_nf_type))) {
                    ogs_assert(!assoc->producer_id);
                    assoc->producer_id = ogs_strdup(nf_instance->id);
                    ogs_assert(assoc->producer_id);
                    client = ogs_sbi_client_find_by_service(
                                nf_instance, service_name);
                    assoc->is_chosen = !headers.target_apiroot;
                    if (!client) {
                        ogs_error("[%s] Cannot find client "
                                "[type:%s target_nf_type:%s service_name:%s]",
                                nf_instance->id,
                                OpenAPI_nf_type_ToString(nf_instance->nf_type),
                                OpenAPI_nf_type_ToString(target_nf_type),
                                OpenAPI_service_name_ToString(service_name));
                    }
                }
            }
        }

        discovery_presence = true;
    }

    assoc->request = request;
    assoc->service_name = service_name;
    assoc->target_nf_type = target_nf_type;
    assoc->requester_nf_type = requester_nf_type;

    /**************************************
     * Send REQUEST message to the Next-SCP
     **************************************/
    if (next_scp) {

        if (false == send_request(
                    next_scp, response_handler, request, true, assoc)) {
            ogs_error("send_request() failed");

            scp_assoc_remove(assoc);
            return OGS_ERROR;
        }

        return OGS_OK;
    }

    /************************************
     * Send REQUEST message to the CLIENT
     ************************************/
    if (headers.target_apiroot || client) {

        /**************************
         * Check if SEPP is needed
         **************************/
        if (headers.target_apiroot &&
            ogs_sbi_fqdn_in_vplmn(headers.target_apiroot) == true) {

            /* Re-Use Custom Header(Target-apiRoot) from Target-apiRoot */
            ogs_assert(!assoc->target_apiroot);
            assoc->target_apiroot = ogs_strdup(headers.target_apiroot);
            ogs_assert(assoc->target_apiroot);

        } else if (client && client->fqdn &&
            ogs_sbi_fqdn_in_vplmn(client->fqdn) == true) {

            /* Generate Custom Header(Target-apiRoot) from Known-Client */
            ogs_assert(!assoc->target_apiroot);
            assoc->target_apiroot = ogs_sbi_client_apiroot(client);
            ogs_assert(assoc->target_apiroot);
        }

        if (assoc->target_apiroot) {

            /* Visited Network requires SEPP */
            sepp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->sepp_instance);

            if (!sepp_client && !nrf_client) {

                ogs_error("No SEPP(%p) and NRF(%p) [%s]",
                        sepp_client, nrf_client, assoc->target_apiroot);

                scp_assoc_remove(assoc);
                return OGS_ERROR;

            } else if (!sepp_client) {

                assoc->request = request;
                ogs_assert(assoc->request);

                assoc->target_nf_type = OpenAPI_nf_type_SEPP;;
                ogs_assert(assoc->request);
                assoc->requester_nf_type = requester_nf_type;
                ogs_assert(assoc->request);

                if (false == send_discover(
                            nrf_client, sepp_discover_handler, assoc)) {
                    ogs_error("send_discover() failed");

                    scp_assoc_remove(assoc);
                    return OGS_ERROR;
                }

                return OGS_OK;
            }
        }

        if (sepp_client) {

            /* Switch to the SEPP client */
            client = sepp_client;

        } else if (headers.target_apiroot) {
            bool rc;
            OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
            char *fqdn = NULL;
            uint16_t fqdn_port = 0;
            ogs_sockaddr_t *addr = NULL, *addr6 = NULL;

            /* Find or Add Client Instance */
            rc = ogs_sbi_getaddr_from_uri(
                    &scheme, &fqdn, &fqdn_port, &addr, &addr6,
                    headers.target_apiroot);
            if (rc == false || scheme == OpenAPI_uri_scheme_NULL) {
                ogs_error("Invalid Target-apiRoot [%s]",
                        headers.target_apiroot);

                scp_assoc_remove(assoc);
                return OGS_ERROR;
            }

            client = ogs_sbi_client_find(scheme, fqdn, fqdn_port, addr, addr6);
            if (!client) {
                ogs_debug("%s: ogs_sbi_client_add()", OGS_FUNC);
                client = ogs_sbi_client_add(
                        scheme, fqdn, fqdn_port, addr, addr6);
                if (!client) {
                    ogs_error("%s: ogs_sbi_client_add() failed", OGS_FUNC);

                    ogs_free(fqdn);
                    ogs_freeaddrinfo(addr);
                    ogs_freeaddrinfo(addr6);
                    scp_assoc_remove(assoc);

                    return OGS_ERROR;
                }
            }
            OGS_SBI_SETUP_CLIENT(assoc, client);

            ogs_free(fqdn);
            ogs_freeaddrinfo(addr);
            ogs_freeaddrinfo(addr6);
        }

        ogs_assert(client);

        if (false == send_authorized(client, nrf_client, request, assoc)) {
            ogs_error("send_authorized() failed");

            scp_assoc_remove(assoc);
            return OGS_ERROR;
        }

        return OGS_OK;
    }

    /*******************************
     * Send DISCOVERY message to NRF
     *******************************/
    if (discovery_presence == true) {

        if (headers.nrf_uri) {
            char *key = NULL;
            char *nnrf_disc = NULL;
            char *nnrf_nfm = NULL;
            char *nnrf_oauth2 = NULL;

            char *tmp = NULL, *p = NULL;
            char *v_start = NULL, *v_end = NULL;

            tmp = ogs_strdup(headers.nrf_uri);
            ogs_assert(tmp);

            for (key = ogs_strtok_r(tmp, ": ", &p);
                    key != NULL; key = ogs_strtok_r(NULL, ": ", &p)) {

                v_start = v_end = NULL;

                while (*p) {
                    if (*p == ';') {
                        if ((v_start && v_end) || !v_start) {
                            p++;
                            break;
                        }
                    } else if (*p == '"') {
                        if (!v_start) v_start = p+1;
                        else if (!v_end) v_end = p;
                    }
                    p++;
                }

                if (v_start && v_end) {
                    int service_name_id = OpenAPI_service_name_NULL;
                    service_name_id = ogs_sbi_service_name_id_from_string(key);
                    switch (service_name_id) {
                    case OpenAPI_service_name_nnrf_nfm:
                        nnrf_nfm = ogs_strndup(v_start, v_end-v_start);
                        break;
                    case OpenAPI_service_name_nnrf_disc:
                        nnrf_disc = ogs_strndup(v_start, v_end-v_start);
                        break;
                    case OpenAPI_service_name_nnrf_oauth2:
                        nnrf_oauth2 = ogs_strndup(v_start, v_end-v_start);
                        break;
                    default:
                        break;
                    }
                }
            }

            ogs_free(tmp);

            /* Find or Add Client Instance */
            if (nnrf_disc) {
                bool rc;
                OpenAPI_uri_scheme_e scheme = OpenAPI_uri_scheme_NULL;
                char *fqdn = NULL;
                uint16_t fqdn_port = 0;
                ogs_sockaddr_t *addr = NULL, *addr6 = NULL;

                rc = ogs_sbi_getaddr_from_uri(
                        &scheme, &fqdn, &fqdn_port, &addr, &addr6, nnrf_disc);
                if (rc == false || scheme == OpenAPI_uri_scheme_NULL) {
                    ogs_error("Invalid nnrf-disc [%s]", nnrf_disc);

                    scp_assoc_remove(assoc);
                    return OGS_ERROR;
                }

                nrf_client = ogs_sbi_client_find(
                        scheme, fqdn, fqdn_port, addr, addr6);
                if (!nrf_client) {
                    ogs_debug("%s: ogs_sbi_client_add()", OGS_FUNC);
                    nrf_client = ogs_sbi_client_add(
                            scheme, fqdn, fqdn_port, addr, addr6);
                    if (!nrf_client) {
                        ogs_error("%s: ogs_sbi_client_add()", OGS_FUNC);

                        ogs_free(fqdn);
                        ogs_freeaddrinfo(addr);
                        ogs_freeaddrinfo(addr6);
                        scp_assoc_remove(assoc);

                        return OGS_ERROR;
                    }
                }
                OGS_SBI_SETUP_CLIENT(assoc, nrf_client);

                ogs_free(fqdn);
                ogs_freeaddrinfo(addr);
                ogs_freeaddrinfo(addr6);
            }

            if (nnrf_nfm) ogs_free(nnrf_nfm);
            if (nnrf_disc) ogs_free(nnrf_disc);
            if (nnrf_oauth2) ogs_free(nnrf_oauth2);
        }

        if (!nrf_client) {
            ogs_error("No NRF");

            scp_assoc_remove(assoc);
            return OGS_ERROR;
        }

        if (!discovery_option->num_of_service_names) {
            ogs_error("No service names");
            scp_assoc_remove(assoc);
            return OGS_ERROR;
        } else if (discovery_option->num_of_service_names > 1) {
    /*
     * TS29.500
     * 6.10.3 NF Discovery and Selection for indirect communication
     *        with Delegated Discovery
     * 6.10.3.2 Conveyance of NF Discovery Factors
     *
     * If the NF service consumer includes more than one service name in the
     * 3gpp-Sbi-Discovery-service-names header, the service name corresponding
     * to the service request shall be listed as the first service name
     * in the header.
     *
     * NOTE 3: The SCP can assume that the service request corresponds
     *         to the first service name in the header.
     */
            discovery_option->num_of_service_names = 1;

            ogs_error("NOTE 3: The SCP can assume that the service request "
                    "corresponds to the first service name in the header "
                    "in TS29.500");
        }

        assoc->request = request;
        ogs_assert(assoc->request);
        assoc->service_name = service_name;
        ogs_assert(assoc->service_name);

        assoc->target_nf_type = target_nf_type;
        ogs_assert(assoc->target_nf_type);
        assoc->requester_nf_type = requester_nf_type;
        ogs_assert(assoc->requester_nf_type);

        if (false == send_discover(nrf_client, nf_discover_handler, assoc)) {
            ogs_error("send_discover() failed");
            scp_assoc_remove(assoc);
            return OGS_ERROR;
        }

        return OGS_OK;
    }

    scp_assoc_remove(assoc);

    /***************************************
     * Receive NOTIFICATION message from NRF
     ***************************************/
    ogs_assert(request);
    ogs_assert(data);

    e = scp_event_new(OGS_EVENT_SBI_SERVER);
    ogs_assert(e);

    e->h.sbi.request = request;
    e->h.sbi.data = data;

    rv = ogs_queue_push(ogs_app()->queue, e);
    if (rv != OGS_OK) {
        ogs_error("ogs_queue_push() failed:%d", (int)rv);

        ogs_event_free(e);
        return OGS_ERROR;
    }

    return OGS_OK;
}

static int response_handler(
        int status, ogs_sbi_response_t *response, void *data)
{
    scp_assoc_t *assoc = data;
    ogs_sbi_stream_t *stream = NULL;
    ogs_pool_id_t stream_id = OGS_INVALID_POOL_ID;

    ogs_assert(assoc);

    stream_id = assoc->stream_id;
    ogs_assert(stream_id >= OGS_MIN_POOL_ID && stream_id <= OGS_MAX_POOL_ID);
    stream = ogs_sbi_stream_find_by_id(stream_id);

    if (status != OGS_OK) {

        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "response_handler() failed [%d]", status);

        /*
         * [Implementation-defined] Jaime (UPV): a producer is not available if the connection fails. One that does not answer in time may have
         * taken the request, and TS 29.500 V19.7.1 clause 6.5.3.3 does not tell when an SCP “detects that the target NF service producer is not
         * available”.
         */
        if (status == OGS_ERROR && stream && reselect(assoc))
            return OGS_OK;
        scp_assoc_remove(assoc);

        if (stream) {
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL,
                    "The producer is not reachable", NULL,
                    "TARGET_NF_NOT_REACHABLE"));
        } else
            ogs_error("STREAM has already been removed [%d]", stream_id);

        return OGS_ERROR;
    }

    ogs_assert(response);

    if (assoc->producer_id)
        ogs_sbi_header_replace(response->http.headers,
                OGS_SBI_CUSTOM_PRODUCER_ID, assoc->producer_id);
    /*
     * TS 29.500 V19.7.1 clause 6.10.4: “the SCP shall include a "3gpp-Sbi-Target-apiRoot" header with value set to the apiRoot of the
     * target HTTP server when forwarding the 2xx HTTP response”, if the SCP has changed the target URI and there is no Location
     */
    if (assoc->is_chosen && !assoc->target_apiroot &&
        response->status >= OGS_SBI_HTTP_STATUS_OK &&
        response->status < 300 &&
        !ogs_sbi_header_find(response->http.headers, OGS_SBI_LOCATION))
        ogs_sbi_header_replace(response->http.headers,
                OGS_SBI_CUSTOM_TARGET_APIROOT, assoc->sent_apiroot);
    /*
     * TS 29.500 V19.7.1 clause 6.10.8.3: “the SCP or SEPP that forwards the
     * HTTP error response towards the HTTP client shall include a Via header”
     */
    if (response->status >= OGS_SBI_HTTP_STATUS_BAD_REQUEST)
        add_via(response->http.headers);
    /*
     * TS 29.500 V19.7.1 clause 6.10.11.2.1: “the SCP may include the access token it has obtained from the NRF in the service response it
     * forwards to the NF service consumer, by including the 3gpp-Sbi-Access-Token header”
     */
    if (assoc->access_token && !ogs_sbi_oauth2_is_challenge(response))
        ogs_sbi_header_replace(response->http.headers,
                OGS_SBI_CUSTOM_ACCESS_TOKEN, assoc->access_token);

    scp_assoc_remove(assoc);

    if (!stream) {
        ogs_error("STREAM has already been removed [%d]", stream_id);
        ogs_sbi_response_free(response);
        return OGS_ERROR;
    }
    ogs_sbi_peer_info_relay_response(stream, response);
    ogs_expect(true == ogs_sbi_server_send_response(stream, response));

    return OGS_OK;
}

/*
 * TS 29.500 V19.7.1 clause 6.10.8.2: “If the NRF rejected an NF discovery
 * request with a 5xx or 429 response, the SCP shall reject the request with a
 * 502 Bad Gateway”, and a 4xx is the one of the NRF.
 */
static int discovery_error(
        const ogs_sbi_message_t *message, const char **cause)
{
    if (message->res_status < OGS_SBI_HTTP_STATUS_BAD_REQUEST ||
        message->res_status >= OGS_SBI_HTTP_STATUS_INTERNAL_SERVER_ERROR ||
        message->res_status == OGS_SBI_HTTP_STATUS_TOO_MANY_REQUESTS)
        return OGS_SBI_HTTP_STATUS_BAD_GATEWAY;

    *cause = message->ProblemDetails ? message->ProblemDetails->cause : NULL;
    return message->res_status;
}

#define TARGET_NF_SET_ID "target-nf-set-id"
#define TARGET_NF_SERVICE_SET_ID "target-nf-service-set-id"

/* The value of a parameter of 3gpp-Sbi-Routing-Binding (TS 29.500 V19.7.1 clause 5.2.3.2.5), to be freed. NULL if it is not there. */
static char *binding_parameter(const char *binding, const char *name)
{
    size_t length = strlen(name);

    while (binding) {
        binding += strspn(binding, "; \t");
        if (!ogs_strncasecmp(binding, name, length) && binding[length] == '=') {
            binding += length + 1;
            return ogs_strndup(binding, strcspn(binding, "; \t"));
        }
        binding = strchr(binding, ';');
    }
    return NULL;
}

/*
 * TS 29.500 V19.7.1 clause 6.5.3.3: “If an SCP detects that the target NF service producer is not available, the SCP shall reselect a new NF
 * service producer based on the Routing Binding Indication”
 *
 * [Not implemented] Jaime (UPV): another NF service instance of the same NF instance, as ogs_sbi_client_find_by_service() knows only one, and
 * the backup NF instances and the AMF sets of the binding, which no NF here gives. The NF set and the NF service set are enough for the PCF of
 * the BSF, the only binding that is sent.
 */
static bool reselect(scp_assoc_t *assoc)
{
    ogs_sbi_discovery_option_t *option = assoc->discovery_option;
    ogs_hash_t *headers = assoc->request->http.headers;
    ogs_sbi_client_t *nrf_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance);
    const char *binding = ogs_sbi_header_find(headers, OGS_SBI_CUSTOM_ROUTING_BINDING);
    const char *retry = ogs_sbi_header_find(headers, OGS_SBI_CUSTOM_RETRY_INFO);
    const char *name = TARGET_NF_SET_ID, *value = NULL;

    if (assoc->nf_set || assoc->target_apiroot || !nrf_client || !assoc->service_name || !assoc->target_nf_type ||
        assoc->target_nf_type == OpenAPI_nf_type_NRF || (retry && !ogs_strcasecmp(retry, "no-retries")) ||
        NF_INSTANCE_CLIENT(ogs_sbi_self()->scp_instance))
        return false;

    assoc->nf_set = binding_parameter(binding, "nfset");
    if (!assoc->nf_set) {
        assoc->nf_set = binding_parameter(binding, "nfserviceset");
        if (assoc->nf_set)
            name = TARGET_NF_SERVICE_SET_ID;
    }
    if (assoc->nf_set) {
        ogs_sbi_discovery_option_add_other_param(option, name, assoc->nf_set);
    } else if (option->other_params) {
        value = ogs_sbi_header_find(option->other_params, TARGET_NF_SET_ID);
        if (!value)
            value = ogs_sbi_header_find(option->other_params, TARGET_NF_SERVICE_SET_ID);
        if (value)
            assoc->nf_set = ogs_strdup(value);
    }
    if (!assoc->nf_set)
        return false;

    ogs_warn("[%s] is not available: another producer of [%s]", assoc->sent_apiroot, assoc->nf_set);
    if (option->target_nf_instance_id) {
        ogs_free(option->target_nf_instance_id);
        option->target_nf_instance_id = NULL;
    }
    option->num_of_service_names = 1;
    return send_discover(nrf_client, nf_discover_handler, assoc);
}

/* Whether the NF is of the set that is asked for, as an NRF may not know the parameter, and is not the one that is not available */
static bool is_of_nf_set(const OpenAPI_nf_profile_t *NFProfile, const scp_assoc_t *assoc)
{
    ogs_sbi_nf_instance_t *nf_instance = ogs_sbi_nf_instance_find(NFProfile->nf_instance_id);
    ogs_sbi_client_t *client = nf_instance ? ogs_sbi_client_find_by_service(nf_instance, assoc->service_name) : NULL;
    OpenAPI_lnode_t *node = NULL, *service_node = NULL;
    bool is_of_set = false;
    char *apiroot = NULL;

    if (!client)
        return false;
    apiroot = ogs_sbi_client_apiroot(client);
    ogs_assert(apiroot);
    if (strcmp(apiroot, assoc->sent_apiroot)) {
        OpenAPI_list_for_each(NFProfile->nf_set_id_list, node)
            is_of_set |= !ogs_strcasecmp(node->data, assoc->nf_set);
        OpenAPI_list_for_each(NFProfile->nf_services, service_node) {
            OpenAPI_nf_service_t *service = service_node->data;

            if (service->service_name == assoc->service_name)
                OpenAPI_list_for_each(service->nf_service_set_id_list, node)
                    is_of_set |= !ogs_strcasecmp(node->data, assoc->nf_set);
        }
    }
    ogs_free(apiroot);
    return is_of_set;
}

static void keep_returned_nf_instances(
        ogs_sbi_discovery_option_t *discovery_option,
        const OpenAPI_search_result_t *SearchResult, const scp_assoc_t *assoc)
{
    OpenAPI_lnode_t *node = NULL;

    if (discovery_option->returned_nf_instances) {
        OpenAPI_list_for_each(discovery_option->returned_nf_instances, node)
            ogs_free(node->data);
        OpenAPI_list_free(discovery_option->returned_nf_instances);
    }
    discovery_option->returned_nf_instances = OpenAPI_list_create();
    ogs_assert(discovery_option->returned_nf_instances);
    OpenAPI_list_for_each(SearchResult->nf_instances, node) {
        OpenAPI_nf_profile_t *NFProfile = node->data;

        if (NFProfile && NFProfile->nf_instance_id &&
            (!assoc->nf_set || is_of_nf_set(NFProfile, assoc)))
            OpenAPI_list_add(discovery_option->returned_nf_instances,
                    ogs_strdup(NFProfile->nf_instance_id));
    }
}

static int nf_discover_handler(
        int status, ogs_sbi_response_t *response, void *data)
{
    int rv, res_status;
    char *strerror = NULL;
    const char *cause = "NF_DISCOVERY_ERROR";
    ogs_sbi_message_t message;

    scp_assoc_t *assoc = data;
    ogs_sbi_stream_t *stream = NULL;
    ogs_pool_id_t stream_id = OGS_INVALID_POOL_ID;

    ogs_sbi_request_t *request = NULL;
    OpenAPI_service_name_e service_name = OpenAPI_service_name_NULL;

    OpenAPI_nf_type_e target_nf_type = OpenAPI_nf_type_NULL;
    OpenAPI_nf_type_e requester_nf_type = OpenAPI_nf_type_NULL;
    ogs_sbi_discovery_option_t *discovery_option = NULL;

    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_client_t *client = NULL;
    ogs_sbi_client_t *sepp_client = NULL;

    ogs_assert(assoc);
    request = assoc->request;
    ogs_assert(request);
    service_name = assoc->service_name;
    ogs_assert(service_name);

    target_nf_type = assoc->target_nf_type;
    ogs_assert(target_nf_type);
    requester_nf_type = assoc->requester_nf_type;
    ogs_assert(requester_nf_type);
    discovery_option = assoc->discovery_option;
    ogs_assert(discovery_option);

    stream_id = assoc->stream_id;
    ogs_assert(stream_id >= OGS_MIN_POOL_ID && stream_id <= OGS_MAX_POOL_ID);
    stream = ogs_sbi_stream_find_by_id(stream_id);

    if (status != OGS_OK) {

        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "nf_discover_handler() failed [%d]", status);

        if (assoc->nf_set)
            cause = "TARGET_NF_NOT_REACHABLE";
        else
            cause = "NRF_NOT_REACHABLE";
        scp_assoc_remove(assoc);

        if (stream) {
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL,
                    "The NRF is not reachable", NULL, cause));
        } else
            ogs_error("STREAM has already been removed [%d]", stream_id);

        return OGS_ERROR;
    }

    ogs_assert(response);

    /* The request has gone with it */
    if (!stream) {
        ogs_error("STREAM has already been removed [%d]", stream_id);
        scp_assoc_remove(assoc);
        ogs_sbi_response_free(response);
        return OGS_ERROR;
    }

    rv = ogs_sbi_parse_response(&message, response);
    if (rv != OGS_OK) {
        strerror = ogs_msprintf("cannot parse HTTP response");
        res_status = OGS_SBI_HTTP_STATUS_BAD_GATEWAY;
        goto cleanup;
    }

    if (message.res_status != OGS_SBI_HTTP_STATUS_OK) {
        strerror = ogs_msprintf("NF-Discover failed [%d]", message.res_status);
        res_status = discovery_error(&message, &cause);
        goto cleanup;
    }

    if (!message.SearchResult) {
        strerror = ogs_msprintf("No SearchResult");
        res_status = OGS_SBI_HTTP_STATUS_BAD_GATEWAY;
        goto cleanup;
    }
    if (!message.SearchResult->validity_period) {
        strerror = ogs_msprintf("No SearchResult->validity_period");
        res_status = OGS_SBI_HTTP_STATUS_BAD_GATEWAY;
        goto cleanup;
    }
    if (!message.SearchResult->nf_instances) {
        strerror = ogs_msprintf("No SearchResult->nf_instances");
        res_status = OGS_SBI_HTTP_STATUS_BAD_GATEWAY;
        goto cleanup;
    }

    ogs_nnrf_disc_handle_nf_discover_search_result(message.SearchResult);

    /*
     * Only the NRF knows which ones match the parameters unknown to the SCP,
     * and which ones the consumer is authorized to access
     */
    keep_returned_nf_instances(discovery_option, message.SearchResult, assoc);

    nf_instance = ogs_sbi_nf_instance_find_by_discovery_param(
            target_nf_type, requester_nf_type, discovery_option);
    if (!nf_instance) {
        strerror = ogs_msprintf("(NF discover) No NF-Instance [%s:%s]",
                    OpenAPI_service_name_ToString(service_name),
                    OpenAPI_nf_type_ToString(requester_nf_type));
        res_status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        cause = "NF_DISCOVERY_FAILURE";
        goto cleanup;
    }

    /* Store NF Service Producer */
    if (assoc->producer_id)
        ogs_free(assoc->producer_id);
    assoc->producer_id = ogs_strdup(nf_instance->id);
    ogs_assert(assoc->producer_id);

    assoc->is_chosen = true;

    client = ogs_sbi_client_find_by_service(nf_instance, service_name);
    if (!client) {
        strerror = ogs_msprintf("(NF discover) No client [%s:%s]",
                    OpenAPI_service_name_ToString(service_name),
                    OpenAPI_nf_type_ToString(requester_nf_type));
        res_status = OGS_SBI_HTTP_STATUS_BAD_REQUEST;
        cause = "NF_DISCOVERY_FAILURE";
        goto cleanup;
    }

    /**************************
     * Check if SEPP is needed
     **************************/
    if (client->fqdn && ogs_sbi_fqdn_in_vplmn(client->fqdn) == true) {

        /* Visited Network requires SEPP */
        sepp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->sepp_instance);
        if (!sepp_client) {
            ogs_error("No SEPP [%s]", client->fqdn);
            strerror = ogs_msprintf("No SEPP [%s]", client->fqdn);
            res_status = OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT;
            cause = "TARGET_NF_NOT_REACHABLE";
            goto cleanup;
        }

        /* Generate Custom Header(Target-apiRoot) from Known-Client */
        ogs_assert(!assoc->target_apiroot);
        assoc->target_apiroot = ogs_sbi_client_apiroot(client);
        ogs_assert(assoc->target_apiroot);

        client = sepp_client;
    }

    if (false == send_authorized(client,
                NF_INSTANCE_CLIENT(ogs_sbi_self()->nrf_instance),
                request, assoc)) {
        strerror = ogs_msprintf("send_authorized() failed");
        res_status = OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT;
        cause = "TARGET_NF_NOT_REACHABLE";
        goto cleanup;
    }

    ogs_sbi_response_free(response);
    ogs_sbi_message_free(&message);

    return OGS_OK;

cleanup:
    ogs_assert(strerror);
    ogs_error("%s", strerror);

    /* The producer of the request is the one that failed */
    if (assoc->nf_set) {
        res_status = OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT;
        cause = "TARGET_NF_NOT_REACHABLE";
    }
    scp_assoc_remove(assoc);

    ogs_assert(true == ogs_sbi_server_send_error(
            stream, res_status, NULL, strerror, NULL, cause));

    ogs_free(strerror);

    ogs_sbi_response_free(response);
    ogs_sbi_message_free(&message);

    return OGS_ERROR;
}

static int sepp_discover_handler(
        int status, ogs_sbi_response_t *response, void *data)
{
    int rv, res_status;
    char *strerror = NULL;
    const char *cause = "NF_DISCOVERY_ERROR";
    ogs_sbi_message_t message;

    scp_assoc_t *assoc = data;
    ogs_sbi_stream_t *stream = NULL;
    ogs_pool_id_t stream_id = OGS_INVALID_POOL_ID;

    ogs_sbi_request_t *request = NULL;

    ogs_sbi_client_t *sepp_client = NULL;

    ogs_assert(assoc);

    stream_id = assoc->stream_id;
    ogs_assert(stream_id >= OGS_MIN_POOL_ID && stream_id <= OGS_MAX_POOL_ID);
    stream = ogs_sbi_stream_find_by_id(stream_id);

    if (status != OGS_OK) {

        ogs_log_message(
                status == OGS_DONE ? OGS_LOG_DEBUG : OGS_LOG_WARN, 0,
                "sepp_discover_handler() failed [%d]", status);

        scp_assoc_remove(assoc);

        if (stream) {
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL,
                    "The NRF is not reachable", NULL, "NRF_NOT_REACHABLE"));
        } else
            ogs_error("STREAM has already been removed [%d]", stream_id);

        return OGS_ERROR;
    }

    ogs_assert(response);

    /* The request has gone with it */
    if (!stream) {
        ogs_error("STREAM has already been removed [%d]", stream_id);
        scp_assoc_remove(assoc);
        ogs_sbi_response_free(response);
        return OGS_ERROR;
    }

    rv = ogs_sbi_parse_response(&message, response);
    if (rv != OGS_OK) {
        strerror = ogs_msprintf("cannot parse HTTP response");
        res_status = OGS_SBI_HTTP_STATUS_BAD_GATEWAY;
        goto cleanup;
    }
    if (message.res_status != OGS_SBI_HTTP_STATUS_OK) {
        strerror = ogs_msprintf("NF-Discover failed [%d]", message.res_status);
        res_status = discovery_error(&message, &cause);
        goto cleanup;
    }
    if (!message.SearchResult) {
        strerror = ogs_msprintf("No SearchResult");
        res_status = OGS_SBI_HTTP_STATUS_BAD_GATEWAY;
        goto cleanup;
    }

    ogs_nnrf_disc_handle_nf_discover_search_result(message.SearchResult);

    /*****************************
     * Check if SEPP is discovered
     *****************************/
    sepp_client = NF_INSTANCE_CLIENT(ogs_sbi_self()->sepp_instance);
    if (!sepp_client) {
        strerror = ogs_msprintf("No SEPP");
        res_status = OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT;
        cause = "TARGET_NF_NOT_REACHABLE";
        goto cleanup;
    }

    ogs_assert(assoc->target_apiroot);
    request = assoc->request;
    ogs_assert(request);

    if (false == send_request(
                sepp_client, response_handler, request, false, assoc)) {
        strerror = ogs_msprintf("send_request() failed");
        res_status = OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT;
        cause = "TARGET_NF_NOT_REACHABLE";
        goto cleanup;
    }

    ogs_sbi_response_free(response);
    ogs_sbi_message_free(&message);

    return OGS_OK;

cleanup:
    ogs_assert(strerror);
    ogs_error("%s", strerror);

    scp_assoc_remove(assoc);

    ogs_assert(true == ogs_sbi_server_send_error(
            stream, res_status, NULL, strerror, NULL, cause));

    ogs_free(strerror);

    ogs_sbi_response_free(response);
    ogs_sbi_message_free(&message);

    return OGS_ERROR;
}

static bool send_discover(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        scp_assoc_t *assoc)
{
    bool rc;
    ogs_sbi_request_t *request = NULL;
    const char *assertion = NULL;

    ogs_assert(client);
    ogs_assert(assoc);

    request = ogs_nnrf_disc_build_discover(
                assoc->target_nf_type, assoc->requester_nf_type,
                assoc->target_nf_type != OpenAPI_nf_type_SEPP ?
                    assoc->discovery_option : NULL);
    if (!request) {
        ogs_error("ogs_nnrf_disc_build_discover() failed");
        return false;
    }

    /* The discovery is for the consumer, if it says who it is */
    assertion = assoc->request ? ogs_sbi_header_find(
            assoc->request->http.headers,
            OGS_SBI_CUSTOM_CLIENT_CREDENTIALS) : NULL;
    if (assertion)
        ogs_sbi_header_set(request->http.headers,
                OGS_SBI_CUSTOM_CLIENT_CREDENTIALS, assertion);
    else
        ogs_sbi_cca_add_of_proxy(request);

    rc = ogs_sbi_client_send_request(client, client_cb, request, assoc);
    ogs_expect(rc == true);

    ogs_sbi_request_free(request);

    return rc;
}

static bool forward_with_token(scp_assoc_t *assoc)
{
    return send_request(
            assoc->client, response_handler, assoc->request, false, assoc);
}

static bool send_authorized(
        ogs_sbi_client_t *client, ogs_sbi_client_t *nrf_client,
        ogs_sbi_request_t *request, scp_assoc_t *assoc)
{
    const char *missing = NULL;

    if (assoc->access_token || !scp_access_token_is_needed(assoc, request))
        return send_request(client, response_handler, request, false, assoc);

    missing = scp_access_token_missing_header(assoc);
    if (missing) {
        ogs_sbi_stream_t *stream = ogs_sbi_stream_find_by_id(assoc->stream_id);

        ogs_error("[%s] No %s", request->h.uri, missing);
        scp_assoc_remove(assoc);
        ogs_assert(stream);
        scp_access_token_send_missing(stream, missing);
        return true;
    }
    if (!nrf_client) {
        ogs_error("No NRF for the access token");
        return false;
    }

    /* It has to be there when the NRF answers */
    if (assoc->client != client)
        OGS_SBI_SETUP_CLIENT(assoc, client);
    return scp_access_token_ask(nrf_client, assoc, forward_with_token);
}

static bool send_request(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb,
        ogs_sbi_request_t *request, bool do_not_remove_custom_header,
        scp_assoc_t *assoc)
{
    bool rc;
    ogs_sbi_request_t scp_request;
    char *uri_apiroot = NULL;

    ogs_assert(client);
    ogs_assert(request);
    ogs_assert(assoc);

    /* Copy Request for sending SCP */
    copy_request(&scp_request, request, do_not_remove_custom_header,
            /* neither the next SCP nor the SEPP */
            !do_not_remove_custom_header && !assoc->target_apiroot);
    ogs_assert(scp_request.http.headers);

    /* Added Custom Header(Target-apiRoot) */
    if (assoc->target_apiroot)
        ogs_sbi_header_set(scp_request.http.headers,
                OGS_SBI_CUSTOM_TARGET_APIROOT, assoc->target_apiroot);

    add_via(scp_request.http.headers);
    ogs_sbi_peer_info_relay_request(client, assoc->producer_id, &scp_request);

    if (assoc->access_token)
        ogs_sbi_header_set(scp_request.http.headers,
                OGS_SBI_AUTHORIZATION, assoc->access_token);

    /* Client ApiRoot */
    uri_apiroot = ogs_sbi_client_apiroot(client);
    ogs_assert(uri_apiroot);
    if (assoc->sent_apiroot)
        ogs_free(assoc->sent_apiroot);
    assoc->sent_apiroot = uri_apiroot;

    /* Setup New URI */
    scp_request.h.uri = ogs_msprintf("%s%s", uri_apiroot, request->h.uri);
    ogs_assert(scp_request.h.uri);

    /* Send the HTTP Request with New URI and HTTP Headers */
    rc = ogs_sbi_client_send_request(client, client_cb, &scp_request, assoc);
    ogs_expect(rc == true);

    ogs_sbi_http_hash_free(scp_request.http.headers);
    ogs_free(scp_request.h.uri);

    return rc;
}

static void copy_request(
        ogs_sbi_request_t *target, ogs_sbi_request_t *source,
        bool do_not_remove_custom_header, bool is_for_target_nf)
{
    ogs_hash_index_t *hi;

    ogs_assert(source);
    ogs_assert(target);

    memset(target, 0, sizeof(*target));

    /* HTTP method/params/content */
    target->h.method = source->h.method;
    target->http.params = source->http.params;
    target->http.content = source->http.content;
    target->http.content_length = source->http.content_length;

    /* HTTP Headers
     *
     * To remove the followings,
     *   Scheme - https
     *   Authority - scp.open5gs.org
     */
    target->http.headers = ogs_hash_make();
    ogs_assert(target->http.headers);

    /* Extract HTTP Header */
    for (hi = ogs_hash_first(source->http.headers);
            hi; hi = ogs_hash_next(hi)) {
        char *key = (char *)ogs_hash_this_key(hi);
        char *val = ogs_hash_this_val(hi);

        if (!key || !val) {
            ogs_error("No Key[%s] Value[%s]", key, val);
            continue;
        }

        /*
         * <RFC 2616>
         *  Each header field consists of a name followed by a colon (":")
         *  and the field value. Field names are case-insensitive.
         */
        if (do_not_remove_custom_header == false &&
            !strcasecmp(key, OGS_SBI_CUSTOM_TARGET_APIROOT)) {
        } else if (do_not_remove_custom_header == false &&
            !strncasecmp(key, OGS_SBI_CUSTOM_DISCOVERY_COMMON,
                strlen(OGS_SBI_CUSTOM_DISCOVERY_COMMON))) {
        } else if (is_for_target_nf &&
            !strcasecmp(key, OGS_SBI_CUSTOM_ROUTING_BINDING)) {
            /*
             * TS 29.500 V19.7.1 clause 6.12.1: “The SCP shall remove the
             * Routing Binding Indication if it forwards the request to the
             * target NF.”
             */
        } else if (!strcasecmp(key, OGS_SBI_SCHEME)) {
        } else if (!strcasecmp(key, OGS_SBI_AUTHORITY)) {
        } else {
            ogs_sbi_header_set(target->http.headers, key, val);
        }
    }
}
