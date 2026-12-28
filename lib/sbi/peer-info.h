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

#ifndef OGS_SBI_PEER_INFO_H
#define OGS_SBI_PEER_INFO_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The 3gpp-Sbi-NF-Peer-Info header field (TS 29.500 V19.7.1 clauses 5.2.3.2.21 and 6.13.3). The library puts it in all the requests and responses of
 * this NF, but in those of an NF that is out of the trust domain.
 */

/* It is put again if the request is sent to another NF */
void ogs_sbi_peer_info_add(ogs_sbi_client_t *client, ogs_sbi_request_t *request);
/* For a request of the collocated NF, when it is not for a service that tells so */
void ogs_sbi_peer_info_set_source(ogs_sbi_request_t *request, const ogs_sbi_nf_instance_t *nf_instance);
/* The NF instance that sends a message, to be freed; NULL if it does not say it */
char *ogs_sbi_peer_info_source(ogs_hash_t *headers);
void ogs_sbi_peer_info_answer(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

/* SCP and SEPP: what they send is of another NF. The producer is that which has been selected, NULL if none has been */
void ogs_sbi_peer_info_relay_request(const ogs_sbi_client_t *next_hop, const char *producer_id, ogs_sbi_request_t *request);
void ogs_sbi_peer_info_relay_response(ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

/* The NF instance that the request goes to, NULL if it is not known */
ogs_sbi_nf_instance_t *ogs_sbi_target_nf_instance(const ogs_sbi_client_t *client, const ogs_sbi_request_t *request);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_PEER_INFO_H */
