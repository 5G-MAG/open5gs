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

#ifndef NEF_NNEF_IPTV_H
#define NEF_NNEF_IPTV_H

#include "relay.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The IPTVConfiguration API of the NEF (TS 29.522 V19.7.0 clause 5.9): the AF configures the Multicast Access Control List of a UE
 * or of a group, and the NEF stores it in the UDR as the IPTV configuration of the Nudr_DataRepository application data (TS 29.519
 * V19.9.0 clauses 6.2.11 and 6.2.12; TS 23.316 V19.2.0 clause 7.7.1.1.4). The GPSI or the external group identifier of the AF is
 * mapped to the SUPI or the internal group identifier by the UDM (Nudm_SubscriberDataManagement, TS 29.503 clause 5.2.2.2.10) before
 * the configuration is stored. The functions on strings below make the checks and the data of each request, so that they run
 * without a peer.
 */
/*
 * The check of an IptvConfigData of the AF (the body of a POST or a PUT, or the representation a PATCH leads to): 0 if it can be
 * served, else the HTTP status of the answer, with the attribute (detail) and the application or protocol cause.
 */
int nef_iptv_check_data(cJSON *doc, const char **detail, const char **cause);
/* The check of an IptvConfigDataPatch of the AF (the multicast address access control entries are checked in the data it leads to) */
int nef_iptv_check_patch(cJSON *patch, const char **detail, const char **cause);

/* What the NEF keeps of an IptvConfigData of the AF: its attributes but "self", with the supported features it negotiated; JSON text */
char *nef_iptv_stored(cJSON *doc);
/* The stored IptvConfigData \p stored_text as the JSON Merge Patch \p patch modifies it, as JSON text; NULL if it is not one */
char *nef_iptv_apply_patch(const char *stored_text, cJSON *patch);
/* The IptvConfigData for the AF from the stored one, with the "self" link \p self_uri when it is not NULL */
char *nef_iptv_af_data(const char *stored_text, const char *self_uri);

/*
 * The identity of the configuration that the UDM maps: the GPSI (\p group false) or the external group identifier (\p group true),
 * a new string; NULL when the data has neither.
 */
char *nef_iptv_identity(const char *stored_text, bool *group);
/* The identifiers the UDM answers with, as {"supi"} or {"interGroupId"}: from the IdTranslationResult, or the GroupIdentifiers */
char *nef_iptv_ids_of_ue(const char *body);
char *nef_iptv_ids_of_group(const char *body);
/* The IptvConfigData of the UDR: the stored data with the SUPI or the internal group identifier of \p ids_text (JSON text) */
char *nef_iptv_udr_data(const char *stored_text, const char *ids_text);
/* The IptvConfigDataPatch of the UDR: the multicast address access control entries of \p patch */
char *nef_iptv_udr_patch(cJSON *patch);

/* The request of the AF; the answer of a producer to the request that the NEF made for it; the end of the wait for that answer */
void nef_iptv_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);
void nef_iptv_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);
void nef_iptv_request_timeout(nef_res_t *res);

/* The request to the UDM (the identifier translation) and to the UDR of the operation that \p res is in; the data is in \p res */
ogs_sbi_request_t *nef_iptv_build_udm_request(nef_res_t *res, void *data);
ogs_sbi_request_t *nef_iptv_build_udr_request(nef_res_t *res, void *data);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NNEF_IPTV_H */
