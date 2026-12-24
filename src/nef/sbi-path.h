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

#ifndef NEF_SBI_PATH_H
#define NEF_SBI_PATH_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The NF instance this process registers at the NRF: NF type NEF, the SCP and the AF as consumers, no NF service unless it requires an access token */
void nef_sbi_build_nf_instance(void);
int nef_sbi_open(void);
void nef_sbi_close(void);

bool nef_sbi_send_request(
        ogs_sbi_nf_instance_t *nf_instance, ogs_sbi_xact_t *xact);

/*
 * Send a request to the producer of \p service_name that the NRF discovery selects, on behalf of the resource \p res and the
 * AF request that arrived on \p stream. The answer to the AF is sent here when the discovery or the sending fails.
 */
int nef_sbi_discover_and_send(
        OpenAPI_service_name_e service_name,
        ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data),
        nef_res_t *res, ogs_sbi_stream_t *stream, void *data);

/*
 * The same for a request that carries an MBS service area (\p area_text, the JSON text of an MbsServiceArea or an
 * ExternalMbsServiceArea): the NRF is asked for the MB-SMFs (with \p discovery_option, which may be NULL, taken over) and the
 * discovery answer is judged by the area, see nef_tmgi_area_discovered(). The answer to the AF is sent there, or here when the discovery cannot start.
 */
int nef_sbi_discover_for_area(
        OpenAPI_service_name_e service_name, ogs_sbi_discovery_option_t *discovery_option,
        ogs_sbi_request_t *(*build)(nef_res_t *res, void *data),
        nef_res_t *res, ogs_sbi_stream_t *stream, void *data, const char *area_text);

#ifdef __cplusplus
}
#endif

#endif /* NEF_SBI_PATH_H */
