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

/* The client for the origin of \p uri (found, or added), NULL when it is not an http or https URI */
ogs_sbi_client_t *smf_mbs_redirect_client(const char *uri);

/* A request as \p request is, for \p uri instead of its own: the method, the headers, the parameters and the content are the
 * same. To be freed with ogs_sbi_request_free(). */
ogs_sbi_request_t *smf_mbs_redirect_clone_request(const ogs_sbi_request_t *request, const char *uri);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_REDIRECT_H */
