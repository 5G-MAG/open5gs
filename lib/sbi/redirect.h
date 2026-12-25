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

#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifndef OGS_SBI_REDIRECT_H
#define OGS_SBI_REDIRECT_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * What a consumer needs to follow the 307 and 308 answers of TS 29.500 clause 6.10.9.1: the target of the redirection, and the
 * client for it. The consumers (the SMF for the notifications and the requests to the PCF, the PCF for the BSF, others) share
 * this one implementation.
 */

/* \p uri is an absolute http or https URI with a host */
bool ogs_sbi_uri_is_absolute_http(const char *uri);

/*
 * The URI that a 307 or 308 answer sends the request to. \p request_uri is the URI of the request that was answered, \p location
 * the Location header of the answer, \p body its content (a RedirectResponse with the cause SCP_REDIRECTION or SEPP_REDIRECTION
 * names the apiRoot of the other proxy, and then the Location is not used and the request goes to that apiRoot with its own path
 * and query). A Location that is an absolute http or https URI is the target; one that is an absolute path is a path on the
 * origin of the request URI. \p *permanent tells that the target replaces the old one for later requests (308 to a target that is
 * not another proxy). NULL, with \p *permanent false, for a status that is not 307 or 308 or an answer that gives no usable target.
 */
char *ogs_sbi_redirect_target(const char *request_uri, int status, const char *location, const char *body, size_t body_len,
        bool *permanent);

/* The client for \p uri (a scheme, a host and a port): the one that exists, else a new one. NULL when \p uri is none. */
ogs_sbi_client_t *ogs_sbi_client_find_or_add_by_uri(const char *uri);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_REDIRECT_H */
