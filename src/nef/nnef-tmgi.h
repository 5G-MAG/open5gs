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

/*
 * The MB-SMF has no notification of the expiry of a TMGI, so the NEF watches the expiry time of the TMGIs of an allocation for
 * the AF that gave a notification URI, and notifies it (ExpiryNotif, POST to the URI) when the time has come.
 */

/*
 * Watch \p tmgis (a JSON array of Tmgi) until \p expiration_time (a DateTime). The TMGIs leave the records that watch them
 * (the refresh of a TMGI moves it to the new time), and \p notif_uri, or the one of a record they left when it is NULL, is
 * where the notification goes. NULL, with nothing watched, if there is no URI or no valid time.
 */
nef_res_t *nef_tmgi_track(const char *notif_uri, cJSON *tmgis, const char *expiration_time);
/* Stop watching \p tmgis, a JSON array of Tmgi (they were deallocated) */
void nef_tmgi_untrack(cJSON *tmgis);
/* The ExpiryNotif of the record \p rec as JSON text (cJSON_free), NULL if it has no TMGI */
char *nef_tmgi_expiry_notif(nef_res_t *rec);
/* The time from \p now to \p expiration_time: 0 if it has passed, negative if it is not a DateTime */
ogs_time_t nef_tmgi_expiry_delay(const char *expiration_time, ogs_time_t now);
/* The timer of \p rec has run out: the AF is notified and the record ends */
void nef_tmgi_expired(nef_res_t *rec);

/* POST /allocate and POST /deallocate of the AF */
void nef_tmgi_handle_request(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, ogs_sbi_request_t *request);

/* The answer of the MB-SMF to a request of nef_tmgi_handle_request() */
void nef_tmgi_handle_response(nef_res_t *res, ogs_sbi_stream_t *stream, ogs_sbi_response_t *response);

/*
 * The NRF answered the discovery of the MB-SMF for an allocation with a service area (nef_sbi_discover_for_area()): the MB-SMF that
 * serves the area gets the request, else the AF is refused. False if the transaction is not one of those, with nothing done.
 * \p SearchResult may be NULL or have no NF instance. The failed discovery is \p status.
 */
bool nef_tmgi_area_discovered(ogs_sbi_xact_t *xact, OpenAPI_search_result_t *SearchResult);
bool nef_tmgi_area_discovery_failed(ogs_sbi_xact_t *xact, int status);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NNEF_TMGI_H */
