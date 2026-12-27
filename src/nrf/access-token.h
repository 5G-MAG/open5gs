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


#ifndef NRF_ACCESS_TOKEN_H
#define NRF_ACCESS_TOKEN_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Nnrf_AccessToken service (TS 29.510 V19.8.0 clauses 5.4 and 6.3): the NRF as the OAuth 2.0 authorization server of the network. Its URIs have no API
 * name nor version, and its request is a form, so it does not go through ogs_sbi_parse_request().
 */

/* The request is for this service, and the NRF has it */
bool nrf_access_token_handles(const ogs_sbi_request_t *request);
void nrf_access_token_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_request_t *request);

/* The NFProfile that an NF has just registered: what it has about the authorization of the NF service consumers is taken from it */
void nrf_access_token_set_profile(ogs_sbi_nf_instance_t *nf_instance, cJSON *profile);

#ifdef __cplusplus
}
#endif

#endif /* NRF_ACCESS_TOKEN_H */
