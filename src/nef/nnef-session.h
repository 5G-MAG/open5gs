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

#ifndef NEF_NNEF_SESSION_H
#define NEF_NNEF_SESSION_H

#include "relay.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBSSession API of the NEF (TS 29.522 V19.7.0 clause 5.20) is served by translation to the Nmbsmf_MBSSession service API
 * of the MB-SMF (TS 29.532 V19.3.0 clause 5.3.2): creation, modification and deletion of an MBS session, and the status
 * subscriptions with their notifications.
 */

/* The resources of the API below the API URI */
typedef enum {
    NEF_SESSION_ROUTE_NONE = 0,
    NEF_SESSION_ROUTE_SESSIONS,     /* /mbs-sessions */
    NEF_SESSION_ROUTE_SESSION,      /* /mbs-sessions/{mbsSessionRef} */
    NEF_SESSION_ROUTE_SUBSCS,       /* /mbs-sessions/subscriptions */
    NEF_SESSION_ROUTE_SUBSC,        /* /mbs-sessions/subscriptions/{subscriptionId} */
    NEF_SESSION_ROUTE_PP,           /* /mbs-pp and /mbs-pp/{mbsPpId}, the MBS parameters provisioning */
} nef_session_route_e;

/* The features of the API (TS 29.522 V19.7.0 table 5.20.6-1) the NEF supports, as bits of the negotiated feature set */
#define NEF_SESSION_FEAT_5MBS2 0x1
#define NEF_SESSION_FEAT_REDUCED_MBS_SERV_AREA 0x2

nef_session_route_e nef_session_route(const char *seg0, const char *seg1, const char *seg2);

/*
 * The checks of the body of a request before it is relayed: 0 if it can be, else the HTTP status of the answer, with the
 * attribute (detail) and the application or protocol cause.
 */
int nef_session_check_create(cJSON *doc, const char **detail, const char **cause);
int nef_session_check_subsc(cJSON *doc, const char **detail, const char **cause);

/* The features both the AF (its suppFeat, may be NULL) and the NEF support */
unsigned nef_session_negotiate(const char *supp_feat);

/*
 * The discovery option for the MB-SMF a request body (JSON text) is sent to: it asks for an MB-SMF whose Nmbsmf_MBSSession service
 * supports the features the body carries that select it (REDCAP, for the NR RedCap UE information); NULL when none is needed, for
 * the default option. To pass to nef_sbi_discover_and_send().
 */
ogs_sbi_discovery_option_t *nef_session_discovery_option(const char *body);

/*
 * The body of the creation request for the MB-SMF (CreateReqData) from the MbsSessionCreateReq \p af; the notification URI of a
 * subscription in it is \p callback when that is not NULL. When the NEF allocated the TMGI \p tmgi_text (JSON text of a Tmgi) for
 * the AF the session is named by it and the allocation request is dropped; the Area Session Policy ID and the indication of the
 * PCF that the PCF returned (MbsAppSessionCtxt \p pcf) are carried on. JSON text for cJSON_free().
 */
char *nef_session_build_create(cJSON *af, const char *callback, const char *tmgi_text, cJSON *pcf);
/*
 * The MbsSessionCreateRsp for the AF from the CreateRspData the MB-SMF answered (JSON text), or NULL if that is not one; the
 * features the AF named are answered when \p af_named_features; the URI of the subscription created with the session is
 * \p subsc_uri when that is not NULL, and the last segment of it is the subscriptionId; the TMGI the NEF allocated and its expiry
 * (\p allocated_text, see nef_session_allocated()) are those of the session when that is not NULL. \p requested_ext_area (JSON text
 * of the extMbsServiceArea of the request, NULL if the AF gave none) tells in which form the reduced service area goes to the AF:
 * as extRedMbsServArea, with the elements of the request that the MB-SMF kept whole, when the AF gave its area as geographical
 * areas or civic addresses and an element is kept whole; else as redMbsServArea, as the MB-SMF gave it.
 */
char *nef_session_af_create_rsp(const char *producer_body, unsigned features, bool af_named_features, const char *subsc_uri,
        const char *allocated_text, const char *requested_ext_area);

/* The first TMGI of a TmgiAllocated answer of the MB-SMF and its expirationTime, as {"tmgi":..., "expirationTime":...}; else NULL */
char *nef_session_allocated(const char *producer_body);
/* The MbsAppSessionCtxt to create at the PCF for the creation request \p af, the session being named by \p tmgi_text when it has no identifier */
char *nef_session_build_pcf_ctxt(cJSON *af, const char *tmgi_text);
/* Whether the creation request \p af is for an MBS session that is part of a location dependent MBS */
bool nef_session_is_location_dependent(cJSON *af);
/*
 * The MBS Session Identifier of the creation request \p af (the session being named by \p tmgi_text when it has no identifier) as the
 * JSON text of the "mbs-session-id" query parameter of the BSF; NULL if the session has no identifier.
 */
char *nef_session_bsf_session_id(cJSON *af, const char *tmgi_text);
/*
 * The instance identifier of the PCF that the answer of the BSF to the retrieval of the PCF binding of an MBS session names, as a new
 * string for ogs_free(); NULL if the answer names none (no binding, or a binding without the instance identifier, or no valid answer).
 */
char *nef_session_bsf_pcf_id(const char *answer);
/*
 * The MBS service area of the body \p body (an MbsSessionCreateReq, or the MbsSession for the MB-SMF), in the form it is there, as the
 * JSON text for cJSON_free(); NULL if the body has none or it is of no form.
 */
char *nef_session_area_text(const char *body);
/* The wait of the subscription \p subsc, whose session ended, is over: the subscription goes */
void nef_session_subsc_ended(nef_res_t *subsc);
/* The creation of the session \p res is taken back (the PCF context and the TMGI the NEF allocated are released) and the resource goes */
void nef_session_drop_creation(nef_res_t *res);
/*
 * The Routing Binding Indication (the value of the 3gpp-Sbi-Routing-Binding field) that the binding of the answer of the BSF gives for
 * the requests to the PCF, as a new string for ogs_free(): "bl=nf-instance; nfinst=<instance id>[; nfset=<set id>]" for the binding
 * level NF_INSTANCE, "bl=nf-set; nfset=<set id>" for NF_SET; NULL if the binding names no level, or not the identifier its level needs.
 */
char *nef_session_bsf_routing_binding(const char *answer);
/*
 * The Routing Binding Indication for the later requests to the PCF that the first Binding Indication of the 3gpp-Sbi-Binding header of an
 * answer gives (\p indication, the value of the header), as a new string for ogs_free(); NULL if there is none, or it names no entity.
 */
char *nef_session_routing_binding_from(const char *indication);
/*
 * A request of the NEF for the session of \p res timed out (no producer answered it). The creation of a session is dropped; but when the
 * BSF was the one that did not answer, the creation goes on with the PCF the NRF discovers and true is returned. False: the AF is to be
 * told that no answer came.
 */
bool nef_session_request_timeout(nef_res_t *res, ogs_sbi_stream_t *stream);
/* What nef_session_pcf_patch() answers when it cannot pass the modification on: the NEF does not serve it, or it cannot be applied */
#define NEF_SESSION_PATCH_NOT_SERVED (-1)
#define NEF_SESSION_PATCH_NOT_APPLICABLE (-2)
#define NEF_SESSION_PATCH_NOT_SUPPORTED (-3)
/*
 * The MbsAppSessionCtxtPatch for the PCF from the PatchItem array \p items of the AF, that is the modifications of the MBS service
 * information, which the PCF holds as \p held (JSON text, NULL for none): 1 with \p patch_text the JSON Merge Patch for the PCF and
 * \p new_held the MBS service information after the modifications, 0 if no item touches it, NEF_SESSION_PATCH_NOT_SERVED if one
 * changes it in a way the NEF does not serve (the removal of the attribute, a copy or a move from outside it) and
 * NEF_SESSION_PATCH_NOT_APPLICABLE if they cannot be applied to \p held.
 */
int nef_session_pcf_patch(cJSON *items, const char *held, char **patch_text, char **new_held);
/*
 * The PatchItem array for the MB-SMF from the PatchItem array \p items of the AF, where the items that modify the MBS service area
 * the AF gave as geographical areas or civic addresses (extMbsServiceArea), which the NEF holds as \p held (JSON text, NULL for none),
 * are one item for the area they result in: 1 with \p patch_text that array (the area translated to the cells and tracking areas the
 * MB-SMF takes, in mbsServiceArea, or its removal) and \p new_held the area after the modifications (JSON text, "null" if removed);
 * 0 if no item touches the area; NEF_SESSION_PATCH_NOT_SERVED for a copy or a move from the area to elsewhere;
 * NEF_SESSION_PATCH_NOT_APPLICABLE if the items cannot be applied to \p held or give an area that is not an external one;
 * NEF_SESSION_PATCH_NOT_SUPPORTED if the area they result in cannot be translated.
 */
int nef_session_area_patch(cJSON *items, const char *held, char **patch_text, char **new_held);
/* The PatchItem array \p patch_text with the item that conveys the indication that the PCF is to be contacted */
char *nef_session_patch_contact_pcf(const char *patch_text);
/* The ProblemDetails of the PCF or the MB-SMF with the cause the API of the NEF has for it; NULL if there is nothing to translate */
char *nef_session_af_problem(const char *producer_body);
/* The MbsSessionUpdateResp for the AF from the UpdateRspData the MB-SMF answered; NULL if the service area was not reduced.
 * \p requested_ext_area is the service area the AF gave in the update as geographical areas or civic addresses (NULL if it gave
 * a service area in another form, or none): the reduced area then goes in that form, as reducedExtMbsServArea. */
char *nef_session_af_update_rsp(const char *producer_body, const char *requested_ext_area);

/* The StatusSubscribeReqData for the MB-SMF from the MbsSessionSubsc \p af, with \p callback as the notification URI */
char *nef_session_build_subscribe(cJSON *af, const char *callback);
/* The AF representation \p af_text of a subscription brought up to what the MB-SMF subscribed (StatusSubscribeRspData text) */
char *nef_session_subsc_answer(const char *af_text, const char *producer_body);
/* The same for the subscription made with an MBS session: what the MB-SMF confirmed is in the mbsSessionSubsc of the MbsSession of \p producer_body */
char *nef_session_subsc_of_creation(const char *af_text, const char *producer_body);
/* The MbsSessionSubsc of the subscription \p id for the AF from its representation \p stored_text (the URI to notify is write-only) */
char *nef_session_af_subsc(const char *stored_text, const char *id);
/* The MbsSessionStatusNotif for the AF from the StatusNotifyReqData \p producer of the MB-SMF; NULL if it has no eventList */
char *nef_session_af_notif(cJSON *producer);

/* The AF request on the API (the API name has been checked) */
void nef_session_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);
/* The answer of the MB-SMF to a request that nef_session_handle_request() relayed for \p res */
void nef_session_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
/* A notification of the MB-SMF at a callback URI of the NEF (NEF_CALLBACK_RESOURCE_SESSION_STATUS) */
void nef_session_handle_notification(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NNEF_SESSION_H */
