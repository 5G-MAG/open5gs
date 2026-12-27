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
#include "nnrf-handler.h"
#include "relay.h"
#include "nnef-relay-api.h"
#include "nnef-tmgi.h"
#include "nnef-session.h"
#include "nnef-pp.h"
#include "nnef-groupmsg.h"
#include "nnef-oauth2.h"
#include "nnef-request.h"
#include "nnef-redirect.h"
#include "nnef-iptv.h"

void nef_state_initial(ogs_fsm_t *s, nef_event_t *e)
{
    nef_sm_debug(e);

    ogs_assert(s);

    OGS_FSM_TRAN(s, &nef_state_operational);
}

void nef_state_final(ogs_fsm_t *s, nef_event_t *e)
{
    nef_sm_debug(e);

    ogs_assert(s);
}

void nef_state_operational(ogs_fsm_t *s, nef_event_t *e)
{
    int rv;
    int service_name_id = OpenAPI_service_name_NULL;

    nef_res_t *res = NULL;
    const nef_api_t *api = NULL;

    ogs_sbi_stream_t *stream = NULL;
    ogs_pool_id_t stream_id = OGS_INVALID_POOL_ID;
    ogs_sbi_request_t *request = NULL;

    ogs_sbi_nf_instance_t *nf_instance = NULL;
    ogs_sbi_subscription_data_t *subscription_data = NULL;
    ogs_sbi_response_t *response = NULL;
    ogs_sbi_message_t message;
    ogs_sbi_xact_t *sbi_xact = NULL;
    ogs_pool_id_t sbi_xact_id = OGS_INVALID_POOL_ID;

    nef_sm_debug(e);

    ogs_assert(s);

    switch (e->h.id) {
    case OGS_FSM_ENTRY_SIG:
        break;

    case OGS_FSM_EXIT_SIG:
        break;

    case OGS_EVENT_SBI_SERVER:
        request = e->h.sbi.request;
        ogs_assert(request);

        stream_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
        ogs_assert(stream_id >= OGS_MIN_POOL_ID &&
                stream_id <= OGS_MAX_POOL_ID);

        stream = ogs_sbi_stream_find_by_id(stream_id);
        if (!stream) {
            ogs_error("STREAM has already been removed [%d]", stream_id);
            break;
        }

        /*
         * The apiNames of the northbound APIs are not in the ServiceName enumeration, so only the header is parsed.
         * Basis: 3GPP TS 29.522 V19.7.0, clause 5.26.1.
         */
        if (nef_uri_is_callback(request->h.uri)) {
            rv = ogs_sbi_parse_header(&message, &request->h);
            if (rv != OGS_OK) {
                ogs_error("cannot parse HTTP header");
                ogs_assert(true ==
                    ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        NULL, "cannot parse HTTP sbi_message", NULL, NULL));
                break;
            }

            if (message.h.resource.component[0] &&
                !strcmp(message.h.resource.component[0], NEF_CALLBACK_RESOURCE_SESSION_STATUS))
                nef_session_handle_notification(stream, &message, request);
            else if (message.h.resource.component[0] &&
                !strcmp(message.h.resource.component[0], NEF_CALLBACK_RESOURCE_GROUP_STATUS))
                nef_groupmsg_handle_notification(stream, &message, request);
            else
                nef_api_handle_notification(stream, &message, request);
            break;
        }

        /* the objects of the group messages are pulled by the MBSTF over HTTP/1.1 from the server the NEF has for them */
        if (nef_uri_is_service(request->h.uri, NEF_OBJECT_API_NAME)) {
            rv = ogs_sbi_parse_header(&message, &request->h);
            if (rv != OGS_OK) {
                ogs_error("cannot parse HTTP header");
                ogs_assert(true ==
                    ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        NULL, "cannot parse HTTP sbi_message", NULL, NULL));
                break;
            }
            nef_groupmsg_handle_object_request(stream, &message, request);
            break;
        }

        if (nef_uri_is_northbound(request->h.uri)) {
            /*
             * A request of an AF to a northbound API needs an access token when the NEF is set to require one (off by default).
             * Basis: 3GPP TS 29.522 V19.7.0, clause 6.
             */
            if (nef_oauth2_reject(stream, request))
                break;

            /*
             * A request that the NEF cannot take as such (a GET that accepts no JSON, a body without Content-Length, more requests than
             * the configured rate) is refused before any API sees it.
             * Basis: 3GPP TS 29.522 V19.7.0, clause 5.29.7.1.
             */
            if (nef_request_reject(stream, request))
                break;

            rv = ogs_sbi_parse_header(&message, &request->h);
            if (rv != OGS_OK) {
                ogs_error("cannot parse HTTP header");
                ogs_assert(true ==
                    ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        NULL, "cannot parse HTTP sbi_message", NULL, NULL));
                break;
            }

            /*
             * An API version of the URI that the NEF does not offer is an unsupported API version.
             * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2.
             */
            if (strcmp(message.h.api.version, OGS_SBI_API_V1) != 0) {
                ogs_error("Not supported version [%s]", message.h.api.version);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        &message, "Not supported version", NULL, "INVALID_API"));
                break;
            }

            /*
             * A NEF that hands its resources over to the alternative NEF redirects every request, the others only the request for a
             * resource they do not hold (the handlers of the APIs redirect that one through nef_relay_send_error()).
             * Basis: 3GPP TS 29.522 V19.7.0, clause 5.20.2.3.3.3.
             */
            nef_redirect_begin(request);
            if (nef_redirect_answer(stream, true)) {
                nef_redirect_end();
                break;
            }

            /*
             * A body of a media type the operation does not take is rejected before anything is relayed.
             * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2.
             */
            response = nef_media_type_check(request, message.h.service.name, message.h.resource.component[0]);
            if (response) {
                if (!ogs_sbi_server_send_response(stream, response))
                    ogs_error("Cannot send the answer to a request");
                break;
            }

            /*
             * A body that cannot be parsed is a request of an invalid format, which no API of the NEF takes.
             * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2.
             */
            if (nef_request_body_malformed(request)) {
                ogs_error("The body of the request is not JSON");
                ogs_assert(true ==
                    ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                        &message, "Invalid message format", NULL, "INVALID_MSG_FORMAT"));
                break;
            }

            if (!strcmp(message.h.service.name, NEF_API_NAME_MBS_TMGI)) {
                nef_tmgi_handle_request(stream, &message, request);
                nef_redirect_end();
                break;
            }
            if (!strcmp(message.h.service.name, NEF_API_NAME_MBS_SESSION)) {
                nef_session_handle_request(stream, &message, request);
                nef_redirect_end();
                break;
            }
            if (!strcmp(message.h.service.name, NEF_API_NAME_MBS_GROUP_MSG)) {
                nef_groupmsg_handle_request(stream, &message, request);
                nef_redirect_end();
                break;
            }
            if (!strcmp(message.h.service.name, NEF_API_NAME_IPTV)) {
                nef_iptv_handle_request(stream, &message, request);
                nef_redirect_end();
                break;
            }

            api = nef_api_find(message.h.service.name, message.h.resource.component[0]);
            if (!api) {
                ogs_error("Invalid resource name [%s]", message.h.resource.component[0]);
                /*
                 * A first segment of the resource path that is none of the resources of the API is not found.
                 * Basis: 3GPP TS 29.500 V19.7.1, clause 5.2.7.2.
                 */
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_NOT_FOUND, &message,
                        "Invalid resource name",
                        message.h.resource.component[0], "RESOURCE_URI_STRUCTURE_NOT_FOUND"));
                break;
            }

            nef_api_handle_request(api, stream, &message, request);
            nef_redirect_end();
            break;
        }

        rv = ogs_sbi_parse_request(&message, request);
        if (rv != OGS_OK) {
            /* 'sbi_message' buffer is released in ogs_sbi_parse_request() */
            ogs_error("cannot parse HTTP sbi_message");
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST, NULL,
                    "cannot parse HTTP sbi_message", NULL,
                    "INVALID_MSG_FORMAT"));
            break;
        }

        if (strcmp(message.h.api.version, OGS_SBI_API_V1) != 0) {
            ogs_error("Not supported version [%s]", message.h.api.version);
            ogs_assert(true ==
                ogs_sbi_server_send_error(
                    stream, OGS_SBI_HTTP_STATUS_BAD_REQUEST,
                    &message, "Not supported version", NULL, "INVALID_API"));
            ogs_sbi_message_free(&message);
            break;
        }

        service_name_id = ogs_sbi_service_name_id_from_string(
                message.h.service.name);
        switch (service_name_id) {
        case OpenAPI_service_name_nnrf_nfm:

            SWITCH(message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_NF_STATUS_NOTIFY)
                SWITCH(message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    ogs_nnrf_nfm_handle_nf_status_notify(stream, &message);
                    break;

                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", message.h.method);
                    ogs_assert(true ==
                        ogs_sbi_server_send_method_not_allowed(
                            stream, &message, "POST"));
                END
                break;

            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        message.h.resource.component[0]);
                ogs_assert(true ==
                    ogs_sbi_server_send_error(
                        stream, OGS_SBI_HTTP_STATUS_NOT_FOUND, &message,
                        "Invalid resource name",
                        message.h.resource.component[0],
                        "RESOURCE_URI_STRUCTURE_NOT_FOUND"));
            END
            break;

        default:
            ogs_error("Invalid API name [%s]", message.h.service.name);
            ogs_assert(true ==
                ogs_sbi_server_send_error(stream,
                    OGS_SBI_HTTP_STATUS_BAD_REQUEST, &message,
                    "Invalid API name", message.h.service.name, "INVALID_API"));
        }

        /* In lib/sbi/server.c, notify_completed() releases 'request' buffer. */
        ogs_sbi_message_free(&message);
        break;

    case OGS_EVENT_SBI_CLIENT:
        ogs_assert(e);

        response = e->h.sbi.response;
        ogs_assert(response);
        /* The answers of the producers the NEF relays to carry the bodies of TS 29.580 and are not parsed here */
        if (response->h.uri && (nef_uri_is_service(response->h.uri, "nmbsf-mbs-us") ||
                                nef_uri_is_service(response->h.uri, "nmbsf-mbs-ud-ingest") ||
                                nef_uri_is_service(response->h.uri, OGS_SBI_SERVICE_NAME_NMBSMF_TMGI) ||
                                nef_uri_is_service(response->h.uri, OGS_SBI_SERVICE_NAME_NMBSMF_MBS_SESSION) ||
                                nef_uri_is_service(response->h.uri, "npcf-mbspolicyauth") ||
                                nef_uri_is_service(response->h.uri, OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_pp)) ||
                                nef_uri_is_service(response->h.uri, OpenAPI_service_name_ToString(OpenAPI_service_name_nudm_sdm)) ||
                                nef_uri_is_service(response->h.uri, OpenAPI_service_name_ToString(OpenAPI_service_name_nudr_dr)) ||
                                nef_uri_is_service(response->h.uri, OpenAPI_service_name_ToString(OpenAPI_service_name_nbsf_management)))) {
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                /* CLIENT_WAIT timer could remove SBI transaction before receiving SBI message */
                ogs_error("SBI transaction has already been removed [%d]", sbi_xact_id);
                ogs_sbi_response_free(response);
                break;
            }

            res = nef_res_find_by_id(sbi_xact->sbi_object_id);
            stream = NULL;
            if (sbi_xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                sbi_xact->assoc_stream_id <= OGS_MAX_POOL_ID)
                stream = ogs_sbi_stream_find_by_id(sbi_xact->assoc_stream_id);

            ogs_sbi_xact_remove(sbi_xact);

            if (res && res->kind == NEF_RES_TMGI_OP)
                nef_tmgi_handle_response(res, stream, response);
            else if (res && (res->kind == NEF_RES_MBS_SESSION || res->kind == NEF_RES_MBS_SESSION_SUBSC ||
                             res->kind == NEF_RES_BG))
                nef_session_handle_response(res, stream, response);
            else if (res && res->kind == NEF_RES_GROUP_MSG)
                nef_groupmsg_handle_response(res, stream, response);
            else if (res && res->kind == NEF_RES_MBS_PP)
                nef_pp_handle_response(res, stream, response);
            else if (res && res->kind == NEF_RES_IPTV_CONFIG)
                nef_iptv_handle_response(res, stream, response);
            else if (res && (api = nef_api_find_by_kind(res->kind)) != NULL)
                nef_api_handle_response(api, res, stream, response);
            else
                ogs_error("The resource of the answer has already gone");

            ogs_sbi_response_free(response);
            break;
        }

        rv = ogs_sbi_parse_response(&message, response);
        if (rv != OGS_OK) {
            ogs_error("cannot parse HTTP response");
            ogs_sbi_message_free(&message);
            ogs_sbi_response_free(response);
            break;
        }

        if (strcmp(message.h.api.version, OGS_SBI_API_V1) != 0) {
            ogs_error("Not supported version [%s]", message.h.api.version);
            ogs_sbi_message_free(&message);
            ogs_sbi_response_free(response);
            break;
        }

        service_name_id = ogs_sbi_service_name_id_from_string(
                message.h.service.name);
        switch (service_name_id) {
        case OpenAPI_service_name_nnrf_nfm:

            SWITCH(message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_NF_INSTANCES)
                nf_instance = e->h.sbi.data;
                ogs_assert(nf_instance);

    /*
     * Guard against dispatching to an FSM that may have been finalized
     * by an asynchronous shutdown triggered by SIGTERM.
     *
     * In init.c’s event_termination(), which can be invoked asynchronously
     * when the process receives SIGTERM, we iterate over all NF instances:
     *     ogs_list_for_each(&ogs_sbi_self()->nf_instance_list, nf_instance)
     *         ogs_sbi_nf_fsm_fini(nf_instance);
     * and call ogs_fsm_fini() on each instance’s FSM. That finalizes the FSM
     * and its state is reset to zero.
     *
     * After event_termination(), any incoming SBI response (such as an NRF
     * client callback arriving after deregistration) would otherwise be
     * dispatched into a dead FSM and trigger an assertion failure.
     *
     * To avoid this, we check OGS_FSM_STATE(&nf_instance->sm):
     *   - If non-zero, the FSM is still active and can safely handle the event.
     *   - If zero, the FSM has already been finalized by event_termination(),
     *     so we log and drop the event to allow graceful shutdown.
     */
                if (OGS_FSM_STATE(&nf_instance->sm)) {
                    e->h.sbi.message = &message;
                    ogs_fsm_dispatch(&nf_instance->sm, e);
                } else
                    ogs_error("NF instance FSM has been finalized");

                break;

            CASE(OGS_SBI_RESOURCE_NAME_SUBSCRIPTIONS)
                subscription_data = e->h.sbi.data;
                ogs_assert(subscription_data);

                SWITCH(message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_POST)
                    if (message.res_status == OGS_SBI_HTTP_STATUS_CREATED ||
                        message.res_status == OGS_SBI_HTTP_STATUS_OK) {
                        ogs_nnrf_nfm_handle_nf_status_subscribe(
                                subscription_data, &message);
                    } else {
                        ogs_error("HTTP response error : %d",
                                message.res_status);
                    }
                    break;

                CASE(OGS_SBI_HTTP_METHOD_PATCH)
                    if (message.res_status == OGS_SBI_HTTP_STATUS_OK ||
                        message.res_status == OGS_SBI_HTTP_STATUS_NO_CONTENT) {
                        ogs_nnrf_nfm_handle_nf_status_update(
                                subscription_data, &message);
                    } else {
                        ogs_error("[%s] HTTP response error [%d]",
                                subscription_data->id ?
                                    subscription_data->id : "Unknown",
                                message.res_status);
                    }
                    break;

                CASE(OGS_SBI_HTTP_METHOD_DELETE)
                    if (message.res_status == OGS_SBI_HTTP_STATUS_NO_CONTENT)
                        ogs_info("[%s] Subscription deleted",
                                subscription_data->id ?
                                    subscription_data->id : "Unknown");
                    else
                        ogs_error("[%s] HTTP response error [%d]",
                                subscription_data->id ?
                                    subscription_data->id : "Unknown",
                                message.res_status);

                    ogs_sbi_subscription_data_remove(subscription_data);
                    break;

                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", message.h.method);
                    ogs_assert_if_reached();
                END
                break;
            
            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        message.h.resource.component[0]);
                ogs_assert_if_reached();
            END
            break;

        case OpenAPI_service_name_nnrf_disc:
            SWITCH(message.h.resource.component[0])
            CASE(OGS_SBI_RESOURCE_NAME_NF_INSTANCES)
                sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
                ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                        sbi_xact_id <= OGS_MAX_POOL_ID);

                sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
                if (!sbi_xact) {
                    /* CLIENT_WAIT timer could remove SBI transaction
                     * before receiving SBI message */
                    ogs_error("SBI transaction has already been removed [%d]",
                            sbi_xact_id);
                    break;
                }

                SWITCH(message.h.method)
                CASE(OGS_SBI_HTTP_METHOD_GET)
                    if (message.res_status == OGS_SBI_HTTP_STATUS_OK) {
                        nef_nnrf_handle_nf_discover(sbi_xact, &message);
                    } else {
                        ogs_error("HTTP response error [%d]",
                                message.res_status);
                        /*
                         * The AF of an allocation with a service area is answered, not left to the timer: no MB-SMF is no MB-SMF that serves it.
                         * Basis: 3GPP TS 29.522 V19.7.0, clause 4.4.29.2.2.
                         */
                        nef_tmgi_area_discovery_failed(sbi_xact, message.res_status);
                    }
                    break;

                DEFAULT
                    ogs_error("Invalid HTTP method [%s]", message.h.method);
                    ogs_assert_if_reached();
                END
                break;

            DEFAULT
                ogs_error("Invalid resource name [%s]",
                        message.h.resource.component[0]);
                ogs_assert_if_reached();
            END
            break;

        default:
            ogs_error("Invalid service name [%s]", message.h.service.name);
            ogs_assert_if_reached();
        }

        ogs_sbi_message_free(&message);
        ogs_sbi_response_free(response);
        break;

    case OGS_EVENT_SBI_TIMER:
        ogs_assert(e);

        switch(e->h.timer_id) {
        case OGS_TIMER_NF_INSTANCE_REGISTRATION_INTERVAL:
        case OGS_TIMER_NF_INSTANCE_HEARTBEAT_INTERVAL:
        case OGS_TIMER_NF_INSTANCE_NO_HEARTBEAT:
        case OGS_TIMER_NF_INSTANCE_VALIDITY:
            nf_instance = e->h.sbi.data;
            ogs_assert(nf_instance);
            ogs_assert(OGS_FSM_STATE(&nf_instance->sm));

            ogs_sbi_self()->nf_instance->load = get_sess_load();

            ogs_fsm_dispatch(&nf_instance->sm, e);
            if (OGS_FSM_CHECK(&nf_instance->sm, ogs_sbi_nf_state_exception))
                ogs_error("[%s:%s] State machine exception [%d]",
                        OpenAPI_nf_type_ToString(nf_instance->nf_type),
                        nf_instance->id, e->h.timer_id);
            break;

        case OGS_TIMER_SUBSCRIPTION_VALIDITY:
            subscription_data = e->h.sbi.data;
            ogs_assert(subscription_data);

            ogs_error("[%s] Subscription validity expired",
                    subscription_data->id ?
                        subscription_data->id : "Unknown");

            /*
             * Helper strdup-s the fields we need, removes the old
             * subscription so the pool slot is freed, then resubscribes.
             */
            (void)ogs_nnrf_nfm_send_nf_status_subscribe_renew(
                    subscription_data);
            break;

        case OGS_TIMER_SUBSCRIPTION_PATCH:
            subscription_data = e->h.sbi.data;
            ogs_assert(subscription_data);

            if (ogs_nnrf_nfm_send_nf_status_update(subscription_data) != true)
                ogs_error("[%s] NF status subscription update failed",
                        subscription_data->id ?
                            subscription_data->id : "Unknown");

            ogs_info("[%s] Need to update Subscription",
                    subscription_data->id);
            break;

        case OGS_TIMER_SBI_CLIENT_WAIT:
            /*
             * ogs_pollset_poll() receives the time of the expiration
             * of next timer as an argument. If this timeout is
             * in very near future (1 millisecond), and if there are
             * multiple events that need to be processed by ogs_pollset_poll(),
             * these could take more than 1 millisecond for processing,
             * resulting in the timer already passed the expiration.
             *
             * In case that another NF is under heavy load and responds
             * to an SBI request with some delay of a few seconds,
             * it can happen that ogs_pollset_poll() adds SBI responses
             * to the event list for further processing,
             * then ogs_timer_mgr_expire() is called which will add
             * an additional event for timer expiration. When all events are
             * processed one-by-one, the SBI xact would get deleted twice
             * in a row, resulting in a crash.
             *
             * 1. ogs_pollset_poll()
             *    message was received and put into an event list,
             * 2. ogs_timer_mgr_expire()
             *    add an additional event for timer expiration
             * 3. message event is processed. (free SBI xact)
             * 4. timer expiration event is processed. (double-free SBI xact)
             *
             * To avoid double-free SBI xact,
             * we need to check ogs_sbi_xact_find_by_id()
             */
            sbi_xact_id = OGS_POINTER_TO_UINT(e->h.sbi.data);
            ogs_assert(sbi_xact_id >= OGS_MIN_POOL_ID &&
                    sbi_xact_id <= OGS_MAX_POOL_ID);

            sbi_xact = ogs_sbi_xact_find_by_id(sbi_xact_id);
            if (!sbi_xact) {
                ogs_error("SBI transaction has already been removed [%d]",
                        sbi_xact_id);
                break;
            }

            if (sbi_xact->assoc_stream_id >= OGS_MIN_POOL_ID &&
                sbi_xact->assoc_stream_id <= OGS_MAX_POOL_ID)
                stream = ogs_sbi_stream_find_by_id(sbi_xact->assoc_stream_id);
            /* Here, we should not use ogs_assert(stream)
             * since 'namf-comm' service has no an associated stream. */

            res = nef_res_find_by_id(sbi_xact->sbi_object_id);
            ogs_sbi_xact_remove(sbi_xact);

            ogs_error("Cannot receive SBI message");
            /* a provisioning at the UDM that nothing answered stops there, the AF is answered below */
            if (res && res->kind == NEF_RES_MBS_PP)
                nef_pp_request_timeout(res);
            if (res && res->kind == NEF_RES_IPTV_CONFIG)
                nef_iptv_request_timeout(res);
            /* a BSF that cannot be reached is not an error of the creation of a session, whose PCF the NRF discovers */
            if (res && nef_session_request_timeout(res, stream))
                break;
            if (stream) {
                ogs_assert(true ==
                    ogs_sbi_server_send_error(stream,
                        OGS_SBI_HTTP_STATUS_GATEWAY_TIMEOUT, NULL,
                        "Cannot receive SBI message", NULL, "TIMED_OUT_REQUEST"));
            }
            break;

        default:
            ogs_error("Unknown timer[%s:%d]",
                    ogs_timer_get_name(e->h.timer_id), e->h.timer_id);
        }
        break;

    case NEF_EVT_TMGI_EXPIRY:
        ogs_assert(e);

        res = nef_res_find_by_id(OGS_POINTER_TO_UINT(e->h.sbi.data));
        if (res && res->kind == NEF_RES_TMGI_ALLOC)
            nef_tmgi_expired(res);
        else
            ogs_error("The TMGI expiry record has already gone");
        break;

    case NEF_EVT_SUBSC_END:
        ogs_assert(e);

        res = nef_res_find_by_id(OGS_POINTER_TO_UINT(e->h.sbi.data));
        if (res && res->kind == NEF_RES_MBS_SESSION_SUBSC)
            nef_session_subsc_ended(res);
        break;

    case NEF_EVT_GM_ANN_WAIT:
        ogs_assert(e);

        res = nef_res_find_by_id(OGS_POINTER_TO_UINT(e->h.sbi.data));
        if (res && res->kind == NEF_RES_GROUP_MSG)
            nef_groupmsg_announcement_wait_over(res);
        else
            ogs_error("The group message delivery that waited for its announcement has already gone");
        break;

    default:
        ogs_error("No handler for event %s", nef_event_get_name(e));
        break;
    }
}
