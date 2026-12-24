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

#ifndef SMF_MBS_AOI_H
#define SMF_MBS_AOI_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Local MBS and location dependent MBS in the SMF: where a UE is, compared with the MBS service area(s) of the multicast MBS
 * session it joins or has joined.
 * Basis: 3GPP TS 23.247 V19.3.0, clauses 6.2.2, 6.2.3, 7.2.4.2 and 7.2.4.3.
 */

/* Whether the MBS session is a local one: it is not location dependent and it has an MBS service area, so it is available within
 * a limited area only. Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.4.3.2. */
bool smf_mbs_sess_is_local(const smf_mbs_sess_t *mbs_sess);

/* Whether the TAI \p tai or the NR cell \p cgi of the UE is in the MBS service area of the MBS session */
bool smf_mbs_sess_covers_location(const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai, const ogs_nr_cgi_t *cgi);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_AOI_H */
