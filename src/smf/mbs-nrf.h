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

#ifndef SMF_MBS_NRF_H
#define SMF_MBS_NRF_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The MB-SMF of this process in the NRF: an NF of its own, collocated with the SMF, whose MbSmfInfo has the TMGI range
 * and the slices of `smf.mbsInfo`, the MB-SMF service area and the multicast MBS sessions it serves. */

/* `smf.mbsInfo`. Returns false, and logs why, when it is not valid. */
bool smf_mbs_nrf_parse_config(ogs_yaml_iter_t *iter);
void smf_mbs_nrf_final(void);

/* A range of MBS Service IDs, start and end, of the key \p name. Returns false, and logs why, when it is not valid. */
bool smf_mbs_nrf_parse_tmgi_range(ogs_yaml_iter_t *iter, const char *name, uint32_t *first, uint32_t *last);

/* The first and the last MBS Service ID that the MB-SMF allocates */
void smf_mbs_nrf_tmgi_range(uint32_t *first, uint32_t *last);

/* Whether \p tmgi is of the PLMN and of the `tmgiRange` of this MB-SMF; false without a range */
bool smf_mbs_nrf_tmgi_is_of_own_range(const ogs_tmgi_t *tmgi);
/* Whether \p tmgi is of the PLMN of this MB-SMF and of the range */
bool smf_mbs_nrf_tmgi_is_of_range(const ogs_tmgi_t *tmgi, uint32_t first, uint32_t last);

/* Whether the MBS Service ID of the PLMN is one of the `sharedTmgis` of this MB-SMF: TMGIs that the operators of a shared
 * NG-RAN associate in it, which no MB-SMF allocates (TS 23.247 V19.3.0 clause 6.18) */
bool smf_mbs_nrf_tmgi_is_shared(const ogs_plmn_id_t *plmn_id, const char *mbs_service_id);

/* The first slice of `smf.mbsInfo`, NULL when it has none */
const ogs_s_nssai_t *smf_mbs_nrf_first_s_nssai(void);

/* The NF instance with the services of the MB-SMF, before the registration of the SMF */
void smf_mbs_nrf_open(void);

/* The multicast MBS session is created, and is served from now until it is removed */
void smf_mbs_nrf_session_created(smf_mbs_sess_t *mbs_sess);
/* The MBS service area of a session changed or the session is out of the list of the sessions: the NRF is told of what
 * is not as it was. */
void smf_mbs_nrf_sessions_changed(void);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_NRF_H */
