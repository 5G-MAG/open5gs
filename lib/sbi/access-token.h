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

#ifndef OGS_SBI_ACCESS_TOKEN_H
#define OGS_SBI_ACCESS_TOKEN_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Consumer of the Nnrf_AccessToken service (TS 29.510 V19.8.0 clause 5.4): the access tokens that this process has, and the requests that wait for one.
 * It is behind ogs_sbi_client_send_request(), so that no NF has to do anything to use it.
 */

void ogs_sbi_access_token_init(void);
void ogs_sbi_access_token_final(void);

/* The request is for a service that needs an access token, and it does not have one of its own */
bool ogs_sbi_access_token_is_needed(const ogs_sbi_request_t *request);
/* ogs_sbi_client_send_request() with an access token, which is asked to the NRF first if there is none; request->h.uri is there */
bool ogs_sbi_access_token_send_request(
        ogs_sbi_client_t *client, ogs_sbi_client_cb_f client_cb, ogs_sbi_request_t *request, void *data);

/* The NF of this process that is the consumer of the service */
ogs_sbi_nf_instance_t *ogs_sbi_access_token_consumer(OpenAPI_service_name_e service);

/* The access token request (TS 29.510 V19.8.0 table 6.3.5.2.2-1), with no uri; target_id can be NULL */
ogs_sbi_request_t *ogs_sbi_access_token_build_request(
        const char *nf_instance_id, OpenAPI_nf_type_e nf_type, const char *target_id, OpenAPI_nf_type_e target_type, const char *scope);
/*
 * The access token of a successful response, to be freed, and the seconds that it can be used, which are less than those of its validity. NULL
 * if the response has none.
 */
char *ogs_sbi_access_token_parse_response(const ogs_sbi_response_t *response, int *seconds);
/* The text can be the credentials of a "Bearer" header field (RFC 6750 section 2.1) */
bool ogs_sbi_is_token68(const char *text);
/* One more parameter of an application/x-www-form-urlencoded body, which is NULL for the first one */
char *ogs_sbi_form_add(char *form, const char *name, const char *value);

/* A copy of a request that can be sent once this one is freed */
ogs_sbi_request_t *ogs_sbi_request_copy(const ogs_sbi_request_t *request);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_ACCESS_TOKEN_H */
