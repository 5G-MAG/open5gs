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

#ifndef SMF_MBS_HTTP_H
#define SMF_MBS_HTTP_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The protocol errors that the MB-SMF generates for a request of Nmbsmf_MBSSession or Nmbsmf_TMGI before the body is read:
 * INVALID_API (400), 429 when smf.mbsRateLimit is set, 406 for a GET that asks for a representation that is not JSON, 501 for a
 * method that no resource of the APIs has, INCORRECT_LENGTH (411), 413, 415 and INVALID_QUERY_PARAM (400), and 503 when
 * smf.mbsOverload is set, and 500 with NF_FAILOVER or NF_SERVICE_FAILOVER for what smf.mbsUnavailable puts out of service, and 504 with
 * TIMED_OUT_REQUEST for a request whose 3gpp-Sbi-Sender-Timestamp and 3gpp-Sbi-Max-Rsp-Time say that its client no longer waits. The access token errors
 * (401 and 403) are answered by lib/sbi when the NF is configured with oauth2.require_token.
 * Basis: 3GPP TS 29.532 V19.3.0, clause 6.1.7.1; 3GPP TS 29.500 V19.7.1, clauses 5.2.7.2 and 5.2.9.
 */

/* smf.mbsRateLimit: at most \p requests requests of the two APIs in a window of \p seconds seconds, then 429 until the window
 * ends. Without the call (the default) there is no limit. Returns false for a value that is not a positive number. */
bool smf_mbs_http_configure_rate_limit(int requests, int seconds);

/* smf.mbsOverload: the MB-SMF is overloaded when more than \p requests requests of the two APIs arrive in a window of \p seconds
 * seconds (the requests that it refuses count too); until the window ends it answers 503. Without the call (the default) it
 * is never overloaded. Returns false for a value that is not a positive number. */
bool smf_mbs_http_configure_overload(int requests, int seconds);

/* smf.mbsUnavailable: the NF, "nf", or the services of the Nmbsmf APIs (nmbsmf-mbssession, nmbsmf-tmgi) that the operator has put out
 * of service, separated by commas or blanks. A request of the two APIs is then answered with 500 and the cause NF_FAILOVER (the NF is
 * out of service, which comes first) or NF_SERVICE_FAILOVER (its service is), before anything else is checked. An empty value puts
 * nothing out of service, which is the default. Returns false, and leaves what was set, for a name that is neither "nf" nor a service
 * of the MB-SMF. */
bool smf_mbs_http_configure_unavailable(const char *value);

/* smf.mbsCongestionScope: "nf" says that the congestion of smf.mbsRateLimit and smf.mbsOverload is that of the NF instance, so that
 * the answers have the causes NF_CONGESTION_RISK (429) and NF_CONGESTION (503); "service", the default, that it is that of the
 * service instance (NF_SERVICE_CONGESTION_RISK and NF_SERVICE_CONGESTION). Returns false for another value, changing nothing. */
bool smf_mbs_http_configure_congestion_scope(const char *scope);

/* The limits, the unavailable NF and services and the state of the windows are dropped (for the tests) */
void smf_mbs_http_reset(void);

/* Answers the request on \p stream and returns true when the MB-SMF rejects it; false when the request is for no Nmbsmf API
 * or is in order. \p now is the time in seconds, for the window of the rate limit. */
bool smf_mbs_http_reject_at(ogs_sbi_stream_t *stream, const ogs_sbi_request_t *request, int64_t now);
bool smf_mbs_http_reject(ogs_sbi_stream_t *stream, const ogs_sbi_request_t *request);

/* 502 Bad Gateway: the status of the answer to the consumer of the MB-SMF when a server that the MB-SMF accessed to fulfil the
 * request (the PCF, the CHF) answered with a 5xx or a 429 */
#define SMF_MBS_HTTP_STATUS_BAD_GATEWAY 502

/* Whether \p inbound_status, the status that an inbound server answered, makes the MB-SMF reject the request of its consumer
 * with 502 and the cause INBOUND_SERVER_ERROR: a 5xx or a 429. If so, sets \p status, \p cause and \p title for the answer;
 * if not, leaves them alone. */
bool smf_mbs_http_inbound_server_error(int inbound_status, int *status, const char **cause, const char **title);

/* An error of an IE or of a query parameter of the request: the IE is named in invalidParams, as the JSON Pointer of the attribute
 * in the body ("/tmgiNumber") or as "query: " and the name of the query parameter */
bool smf_mbs_http_send_ie_error(ogs_sbi_stream_t *stream, int status, ogs_sbi_message_t *message, const char *title,
        const char *detail, const char *cause, const char *param);

/* 404 with the cause RESOURCE_URI_STRUCTURE_NOT_FOUND: no resource of the API has the first segment of the path of \p message */
void smf_mbs_http_resource_not_found(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* Whether the path of \p message has a segment after the ones of a resource of its API, such as /tmgi/x or /mbs-sessions/{ref}/x:
 * a part that no resource has. What follows /mbs-sessions/contexts is left to the dispatcher. */
bool smf_mbs_http_resource_uri_has_extra_segment(const ogs_sbi_message_t *message);

/* 404 with the cause SUBSCRIPTION_NOT_FOUND: the subscription that \p message names is not held */
void smf_mbs_http_subscription_not_found(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* The body of \p request could not be parsed: for a request of Nmbsmf_MBSSession or Nmbsmf_TMGI answers 400 with the cause
 * INVALID_MSG_FORMAT and returns true; for any other request returns false and answers nothing */
bool smf_mbs_http_answer_unparsable(ogs_sbi_stream_t *stream, const ogs_sbi_request_t *request);

/* 405 with the Allow header field: \p allow lists the methods of the target resource, as "POST, DELETE" */
void smf_mbs_http_method_not_allowed(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, const char *allow);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_HTTP_H */
