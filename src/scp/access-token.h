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


#ifndef SCP_ACCESS_TOKEN_H
#define SCP_ACCESS_TOKEN_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Authorization in indirect communication with delegated discovery (TS 29.500 V19.7.1 clause 6.10.11.2): the SCP asks the NRF for the access token that
 * the NF service consumer needs, and gives it back with the response.
 */

/* The request goes to a producer that the SCP has selected, and the consumer has no access token for it */
bool scp_access_token_is_needed(const scp_assoc_t *assoc, const ogs_sbi_request_t *request);

/*
 * Ask the NRF for the token, and then call forward() with it in assoc->access_token. If there is no token, the request is answered, and assoc
 * is removed. False if it could not be asked for, when nothing has been done.
 */
typedef bool (*scp_access_token_forward_f)(scp_assoc_t *assoc);
bool scp_access_token_ask(ogs_sbi_client_t *nrf_client, scp_assoc_t *assoc, scp_access_token_forward_f forward);

/* The header field of the request that the token needs, and that is not there; NULL if there is nothing missing */
/* The request is from the NF that it says; if it is not, the answer has been sent */
bool scp_access_token_check_consumer(const ogs_sbi_request_t *request, ogs_sbi_stream_t *stream);
const char *scp_access_token_missing_header(const scp_assoc_t *assoc);
void scp_access_token_send_missing(ogs_sbi_stream_t *stream, const char *param);

#ifdef __cplusplus
}
#endif

#endif /* SCP_ACCESS_TOKEN_H */
