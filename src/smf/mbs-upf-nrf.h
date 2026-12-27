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

#ifndef SMF_MBS_UPF_NRF_H
#define SMF_MBS_UPF_NRF_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MB-SMF discovers the MB-UPFs at the NRF, when smf.mbsUpfDiscovery is enabled: it asks the NRF for the MB_UPF instances
 * every `interval` seconds and adds each one it has no PFCP peer for to its PFCP peers, with the DNNs of its MbUpfInfoList,
 * so that the selection of the MB-UPF of an MBS session (smf_mbs_sess_select_upf()) takes it with the MB-UPFs of the
 * configuration (smf.pfcp.client.upf).
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.1.3.
 */

/* smf.mbsUpfDiscovery: `enabled` is true or false, `interval` (seconds, a positive number) is required with true; false
 * when the values are not acceptable */
bool smf_mbs_upf_nrf_configure(const char *enabled, const char *interval);
bool smf_mbs_upf_nrf_is_enabled(void);

/* start and stop the discovery (the timer); with it enabled and no NRF configured it does not start */
void smf_mbs_upf_nrf_open(void);
void smf_mbs_upf_nrf_close(void);

/* the discovery request for the NRF: the MB_UPF instances, asked for by the MB-SMF (NULL when it cannot be built) */
ogs_sbi_request_t *smf_mbs_upf_nrf_build_request(void);

/*
 * The PFCP peers the MB_UPF profiles of \p SearchResult make: one for each profile whose address is that of no peer yet,
 * with the DNNs of its MbUpfInfoList, to the PFCP port; when \p start the peer starts to associate as those of the
 * configuration do. Returns how many were added.
 */
int smf_mbs_upf_nrf_add_peers(OpenAPI_search_result_t *SearchResult, bool start);

/* the answer of the NRF to the discovery (the event of the response, which carries no SBI transaction) */
void smf_mbs_upf_nrf_handle_discover(ogs_sbi_message_t *recvmsg);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_UPF_NRF_H */
