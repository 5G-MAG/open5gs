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


#ifndef OGS_SBI_OVERLOAD_H
#define OGS_SBI_OVERLOAD_H

#if !defined(OGS_SBI_INSIDE) && !defined(OGS_SBI_COMPILATION)
#error "This header cannot be included directly."
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Overload control based on HTTP status codes (TS 29.500 V19.7.1 clause 6.4.2): a
 * server that answers 503 or 429 with Retry-After gets no more requests until
 * then. They go to another NF instance if there is one, and the others are
 * answered here with a 503.
 */

/* The response of the server of the client */
void ogs_sbi_overload_update(
        ogs_sbi_client_t *client, const ogs_sbi_response_t *response);
bool ogs_sbi_client_is_overloaded(const ogs_sbi_client_t *client);

/* Calls client_cb later with a 503, as the server would do */
void ogs_sbi_overload_reject(const ogs_sbi_client_t *client,
        ogs_sbi_client_cb_f client_cb,
        const ogs_sbi_request_t *request, void *data);

void ogs_sbi_overload_final(void);

#ifdef __cplusplus
}
#endif

#endif /* OGS_SBI_OVERLOAD_H */
