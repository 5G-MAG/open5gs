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

#ifndef SMF_MBS_SBI_H
#define SMF_MBS_SBI_H

#include "context.h"
#include "event.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The answer of a request. \p message is NULL when nobody answered, and has only the status (res_status), and the
 * ProblemDetails of an error, when \p parse was not asked for. \p location is the URI that a 308 Permanent Redirect gave for the resource, NULL without one. */
typedef void (*smf_mbs_sbi_answer_f)(uint32_t key, ogs_sbi_message_t *message, const char *location);

/* Sends \p request, which is taken, to \p client and calls \p answered, if any, with \p key once it is answered. The
 * redirections of the answer (307 and 308) are followed. Returns false, without calling it, if it cannot be sent. */
bool smf_mbs_sbi_send(ogs_sbi_client_t *client, ogs_sbi_request_t *request, bool parse, smf_mbs_sbi_answer_f answered,
        uint32_t key);

/* Follows the redirection \p response of \p request, which was sent by other means and is taken; \p answered is called as by
 * smf_mbs_sbi_send(), with the answer parsed. Returns false, without calling it, if it cannot be followed. */
bool smf_mbs_sbi_redirect(ogs_sbi_request_t *request, const ogs_sbi_response_t *response, smf_mbs_sbi_answer_f answered,
        uint32_t key);

/* NF Discovery of \p nf_type at the NRF with \p option, which is taken: the answer has the SearchResult, whose NF instances
 * are in the NF instances of the SMF already */
bool smf_mbs_sbi_discover(OpenAPI_nf_type_e nf_type, ogs_sbi_discovery_option_t *option, smf_mbs_sbi_answer_f answered,
        uint32_t key);

/* Whether a request of a consumer fails with 502 INBOUND_SERVER_ERROR because another NF answered \p status:
 * TS 29.500 V19.7.1 clause 6.4.2.1: “the former NF Service Producer shall reject the service request from the NF Service Consumer with a 502 Bad Gateway HTTP error response including the "problemDetails" with the "cause" attribute set to "INBOUND_SERVER_ERROR".”
 * for 503 and 429, and
 * TS 29.500 V19.7.1 table 5.2.7.2-1: “The request is rejected due to the receipt of an 5xx error from an inbound server” */
bool smf_mbs_sbi_is_inbound_server_error(int status);
#define SMF_MBS_INBOUND_SERVER_ERROR "INBOUND_SERVER_ERROR"

/* Whether the subscription whose notification got the answer \p message is over, by TS 29.500 V19.7.1 clause 6.2.3:
 * “An NF Service Producer that sends a notification request should consider that the subscription is no longer valid and terminate the subscription, if it receives any of the following response codes and application errors:”
 * 400 RESOURCE_CONTEXT_NOT_FOUND and 404 SUBSCRIPTION_NOT_FOUND, and with any other 404, by
 * TS 29.500 V19.7.1 clause 6.2.3: “may consider that the subscription is no longer valid and terminate the subscription”.
 * [Implementation-defined] Jaime (UPV): the first of those other 404 ends it. */
bool smf_mbs_sbi_subscription_is_unknown(const ogs_sbi_message_t *message);

/* SMF_EVT_MBS_SBI_ANSWER */
void smf_mbs_sbi_handle_answer(smf_event_t *e);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_SBI_H */
