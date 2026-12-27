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

#ifndef NEF_NNEF_REDIRECT_H
#define NEF_NNEF_REDIRECT_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * HTTP redirection (307 Temporary Redirect, 308 Permanent Redirect) of the northbound APIs of the NEF: a request that the NEF does
 * not serve is answered with the Location of the alternative NEF that nef.redirect names. Without that configuration the NEF never
 * redirects.
 * Basis: 3GPP TS 29.522 V19.7.0, tables 5.20.2.2.3.1-3 and 5.27.2.2.3.1-3 (the 307 and 308 rows); 3GPP TS 29.500 V19.7.1, clause 6.10.9.1.
 */

/* nef.redirect: \p uri is the apiRoot of the alternative NEF (an http or https URI without a path); \p nf_instance_id (NULL for none)
 * is its NF instance ID (the 8-4-4-4-12 hexadecimal form), given in 3gpp-Sbi-Target-Nf-Id as nfinst=<ID>; \p status is "307" (the default for NULL) or "308"; \p when is
 * "unknownResource" (the default for NULL: a request for a resource this NEF does not hold) or "always" (every request, for a NEF
 * that hands its resources over). Returns false when the values are not acceptable. */
bool nef_redirect_configure(const char *uri, const char *nf_instance_id, const char *status, const char *when);
bool nef_redirect_is_enabled(void);
/* forgets the configuration (for tests) */
void nef_redirect_reset(void);

/* The request that is being dispatched: the Location of a redirection has its path and its query. Called by the dispatcher before the
 * handler of a request of a northbound API, and nef_redirect_end() after it: a redirection is only for the request that is being
 * dispatched. */
void nef_redirect_begin(const ogs_sbi_request_t *request);
void nef_redirect_end(void);

/* The response that redirects the request given to nef_redirect_begin(): always, or when \p resource_known is false. NULL when the NEF
 * is not configured to redirect it, which leaves the request to the handler. To be freed by sending it. */
ogs_sbi_response_t *nef_redirect_response(bool resource_known);

/* Answers the request being dispatched with the redirection of nef_redirect_response() and returns true; false when there is none */
bool nef_redirect_answer(ogs_sbi_stream_t *stream, bool resource_known);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NNEF_REDIRECT_H */
