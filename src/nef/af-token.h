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

#ifndef NEF_AF_TOKEN_H
#define NEF_AF_TOKEN_H

#include "northbound.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The access tokens of the AFs.
 *
 * TS 29.522 V19.8.0 clause 6: “When CAPIF is not supported and/or not used, the access to the NEF Northbound APIs shall be authorized by means of OAuth2 protocol (see IETF RFC 6749 [13]), based on local configuration, using the "Client Credentials" authorization grant as defined in clause 12.4 of 3GPP TS 33.501 [6].”
 *
 * [Implementation-defined] Jaime (UPV): the authorization server is not the NEF. RFC 6749 leaves open what a token is: here, a JWT that the server
 * signs, whose "client_id" (RFC 9068), or "sub" without it, is the "afId". Without nef.northbound.oauth2 no token is asked for.
 */

/* The "oauth2" section of "northbound" */
int nef_af_token_parse_config(ogs_yaml_iter_t *parent);
void nef_af_token_final(void);

/*
 * The request for a northbound API can go on, and the transaction has its client_id if it needs a token. Otherwise it has been
 * answered.
 */
bool nef_af_token_authorize(nef_txn_t *txn, const ogs_sbi_request_t *request, const nef_api_t *api, ogs_sbi_server_t *server);

#ifdef __cplusplus
}
#endif

#endif /* NEF_AF_TOKEN_H */
