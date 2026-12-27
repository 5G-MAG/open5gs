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


#ifndef OGS_SBI_REDIRECT_H
#define OGS_SBI_REDIRECT_H

#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * [Implementation-defined] Jaime (UPV): the redirections that one request
 * follows, so that two servers that redirect to each other end; TS 29.500
 * V19.7.1 clause 6.4.2.4 only says “the client shall be responsible of the
 * detection of infinite redirection loops.”
 */
#define OGS_SBI_MAX_REDIRECTIONS 3

/* 307 Temporary Redirect or 308 Permanent Redirect */
bool ogs_sbi_is_redirection(int status);

/*
 * [Not implemented] Jaime (UPV): the URI that an NF keeps of a resource does not
 * change after a 308, and the requests that follow are redirected again. RFC
 * 9110 section 15.4.9 only recommends to use the new one, and TS 29.500 does
 * not ask for it.
 *
 * Where to send the request again after a redirection; NULL if it is not known.
 * The URI of the request becomes the one of the Location, and the client is
 * for ogs_sbi_send_request_to_client(). If the redirection is to another SCP or
 * SEPP, is_proxy is set and the client is for
 * ogs_sbi_client_send_via_scp_or_sepp().
 */
ogs_sbi_client_t *ogs_sbi_redirect(ogs_sbi_request_t *request,
        const ogs_sbi_response_t *response, bool *is_proxy);

/* The client of the authority of a URI, which is made if there is none */
ogs_sbi_client_t *ogs_sbi_client_from_uri(const char *uri);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_REDIRECT_H */
