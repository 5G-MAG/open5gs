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

#ifndef SMF_MBS_REDIRECT_H
#define SMF_MBS_REDIRECT_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * HTTP redirection (307 Temporary Redirect, 308 Permanent Redirect) of the Nmbsmf services.
 *
 * As a client the MB-SMF sends a notification again to the URI that the Location header of a 307 or 308 answer gives (or to the
 * apiRoot of the SCP that a RedirectResponse names), at most SMF_MBS_REDIRECT_MAX_HOPS times for one notification.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 6.10.9.1; 3GPP TS 29.532 V19.3.0, clause 6.2.5.2.3.1.
 */

/* the number of redirections that one request follows; a limit to end a loop of redirections (no clause gives it) */
#define SMF_MBS_REDIRECT_MAX_HOPS 3

/*
 * The URI that a request is to be sent to again after its answer: \p status is 307 or 308; \p location is the Location header
 * of the answer (NULL for none); \p body, of \p body_len octets, is its body (NULL for none); \p request_uri is the URI that was
 * asked. A RedirectResponse in the body with the cause "SCP_REDIRECTION" (or "SEPP_REDIRECTION") gives the apiRoot of the SCP
 * (or SEPP) and the Location header is then ignored; the path of the request goes on it. Otherwise the Location header is
 * the URI (a reference that starts with "/" goes on the scheme and authority of \p request_uri). *permanent is set to
 * whether the redirection is permanent (308 without an SCP or SEPP). Returns NULL, with nothing to resend, when there is no
 * usable URI. The result is to be freed with ogs_free().
 */
char *smf_mbs_redirect_target_uri(const char *request_uri, int status, const char *location, const char *body,
        size_t body_len, bool *permanent);

/*
 * As a server the MB-SMF can answer a request of the Nmbsmf_MBSSession and Nmbsmf_TMGI services with 307 or 308 to the other
 * MB-SMF of its NF set that smf.mbsRedirect names. Without that configuration it never does.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 6.10.9.1; 3GPP TS 29.532 V19.3.0, clause 6.2.3.2.3.1.
 */

/* smf.mbsRedirect: \p uri is the apiRoot of the other MB-SMF (an http or https URI without a path); \p nf_instance_id (NULL for
 * none) is its NF instance ID (the 8-4-4-4-12 hexadecimal form), given in 3gpp-Sbi-Target-Nf-Id as nfinst=<ID>; \p status is "307" (the default for NULL) or "308"; \p when is
 * "unknownResource" (the default for NULL: a request for a resource this MB-SMF does not hold) or "always" (every request, for an
 * MB-SMF that hands its sessions over). Returns false when the values are not acceptable. */
bool smf_mbs_redirect_configure(const char *uri, const char *nf_instance_id, const char *status, const char *when);
bool smf_mbs_redirect_is_enabled(void);
/* forgets the configuration (for tests) */
void smf_mbs_redirect_reset(void);

/*
 * The request that is being dispatched: the Location of a redirection has its path and its query, which the message the handlers
 * get no longer has. Called by the dispatcher before the handler of a request of the two services, which answers at once.
 */
void smf_mbs_redirect_begin(const ogs_sbi_request_t *request);

/*
 * Answers \p message with the redirection when it is configured for the request: always, or when \p resource_known is false.
 * The Location header is the apiRoot of smf.mbsRedirect with the path and the query of the request given to
 * smf_mbs_redirect_begin(). Returns whether the answer was sent; false leaves the request to the handler.
 */
bool smf_mbs_redirect_answer(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, bool resource_known);

/* The client for the origin of \p uri (found, or added), NULL when it is not an http or https URI */
ogs_sbi_client_t *smf_mbs_redirect_client(const char *uri);

/* A request as \p request is, for \p uri instead of its own: the method, the headers, the parameters and the content are the
 * same. To be freed with ogs_sbi_request_free(). */
ogs_sbi_request_t *smf_mbs_redirect_clone_request(const ogs_sbi_request_t *request, const char *uri);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_REDIRECT_H */
