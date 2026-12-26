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

#ifndef SMF_MBS_ACTIVITY_H
#define SMF_MBS_ACTIVITY_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The activation and the deactivation of a multicast MBS session (TS 23.247 V19.3.0 clause 7.2.5), by the activityStatus of an
 * Update or, with smf.mbsInactivityTime, by the traffic that the MB-UPF sees */

/* The session takes the activity status, and the MB-UPF, the SMFs, the AMFs and the joined UEs of this SMF are told.
 * \p by_traffic: an inactive session is to be active again when MBS data arrives. */
void smf_mbs_sess_set_activity_status(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_session_activity_status_e status,
        bool by_traffic);

/* The configuration smf.mbsInactivityTime, in seconds. Returns false when it is not a positive number. */
bool smf_mbs_inactivity_time_configure(const char *value);

/* The User Plane Inactivity Timer for the MB-UPF in seconds, 0 when it is not to report the inactivity of the session */
uint32_t smf_mbs_sess_inactivity_timer(const smf_mbs_sess_t *mbs_sess);

/* The MB-UPF reports that no MBS data came during that time, or that MBS data came which it buffers */
void smf_mbs_sess_inactivity_reported(smf_mbs_sess_t *mbs_sess);
void smf_mbs_sess_data_reported(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_ACTIVITY_H */
