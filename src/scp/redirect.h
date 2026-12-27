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

#ifndef SCP_REDIRECT_H
#define SCP_REDIRECT_H

#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The redirection of an HTTP request to a different SCP (307 Temporary Redirect or 308 Permanent Redirect). An SCP that redirects
 * answers with a RedirectResponse whose cause is SCP_REDIRECTION and whose targetScp is the apiRoot of the other SCP. Without the
 * configuration scp.redirect the SCP never redirects.
 * Basis: 3GPP TS 29.500 V19.7.1, clause 6.10.9.1.
 */

/* scp.redirect: \p uri is the apiRoot of the other SCP (an http or https URI without a path), \p status is "307" (the default for
 * NULL) or "308". Returns false when the values are not acceptable. */
bool scp_redirect_configure(const char *uri, const char *status);
bool scp_redirect_is_enabled(void);
/* forgets the configuration (for tests) */
void scp_redirect_reset(void);

/* The response that redirects \p request to the other SCP; NULL when the SCP is not configured to redirect. To be freed by sending it. */
ogs_sbi_response_t *scp_redirect_response(const ogs_sbi_request_t *request);

#ifdef __cplusplus
}
#endif

#endif /* SCP_REDIRECT_H */
