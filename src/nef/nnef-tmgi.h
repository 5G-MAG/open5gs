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
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef NEF_NNEF_TMGI_H
#define NEF_NNEF_TMGI_H

#include "relay.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBSTMGI API of the NEF (TS 29.522 V19.7.0 clause 5.19) is served by translation to the Nmbsmf_TMGI service API of the
 * MB-SMF (TS 29.532 V19.3.0 clause 5.2.2): POST /allocate to POST /tmgi, POST /deallocate to DELETE /tmgi.
 */

#define NEF_TMGI_OP_ALLOCATE "allocate"
#define NEF_TMGI_OP_DEALLOCATE "deallocate"

/*
 * The checks of the body of a request before it is relayed: 0 if it can be, else the HTTP status of the answer, with the
 * attribute (detail) and the application or protocol cause.
 */
int nef_tmgi_check_allocate(cJSON *doc, const char **detail, const char **cause);
int nef_tmgi_check_deallocate(cJSON *doc, const char **detail, const char **cause);

/* The MB-SMF request that allocates (data: the JSON text of the tmgiParams) or deallocates (data: the cJSON array of Tmgi) */
ogs_sbi_request_t *nef_tmgi_build_allocate(nef_res_t *res, void *data);
ogs_sbi_request_t *nef_tmgi_build_deallocate(nef_res_t *res, void *data);

/* The TmgiAllocResponse for \p content, the TmgiAllocated of the MB-SMF; NULL if it is not JSON. \p supp_feat is the AF's. */
char *nef_tmgi_wrap_allocated(const char *content, const char *supp_feat);

/* POST /allocate and POST /deallocate of the AF */
void nef_tmgi_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);

/* The answer of the MB-SMF to a request of nef_tmgi_handle_request() */
void nef_tmgi_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NNEF_TMGI_H */
