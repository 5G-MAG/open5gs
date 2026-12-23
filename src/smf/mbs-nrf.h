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

#ifndef SMF_MBS_NRF_H
#define SMF_MBS_NRF_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBS sessions the MB-SMF serves, in the mbsSessionList of the MbSmfInfo of its NF profile at the NRF (what a discovery of
 * an MB-SMF by MBS Session ID and Area Session ID is answered from).
 *
 * A multicast MBS session is put in the list when it is created and its MBS Session ID is not in the profile already (a
 * location independent session with a TMGI of a TMGI range of the profile is), and a location dependent one with the MBS service
 * area of each of its parts, which share the MBS Session ID and have an Area Session ID each. The list is changed by an NFUpdate of
 * one entry (add, replace, remove), and with the last entry the list is removed (it has 1..N entries). A change is sent when the
 * NF is registered; otherwise the registration that follows carries the list as it is kept.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.1.2; 3GPP TS 29.510 V19.8.0, clauses 5.2.2.3.1B and 6.1.6.2.87.
 */

/* the MBS session was created (its Create is answered) */
void smf_mbs_nrf_session_created(smf_mbs_sess_t *mbs_sess);

/* the MBS service area of the MBS session changed */
void smf_mbs_nrf_session_changed(smf_mbs_sess_t *mbs_sess);

/* the MBS session is released, called before it is removed */
void smf_mbs_nrf_session_released(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_NRF_H */
