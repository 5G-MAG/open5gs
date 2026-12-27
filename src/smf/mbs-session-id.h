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

#ifndef SMF_MBS_SESSION_ID_H
#define SMF_MBS_SESSION_ID_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The NID of the MBS session ID of an SNPN: the one of the request (NULL if it gave none), else the one of this MB-SMF;
 * none for a PLMN. The MbsSessionId that the answers of the MB-SMF give for a session: by its TMGI, or by its SSM (with
 * the TMGI of the session too when there is a NID, which is used together with the TMGI), and the NID. */
void smf_mbs_sess_assign_nid(smf_mbs_sess_t *mbs_sess, const char *requested_nid);
OpenAPI_mbs_session_id_t *smf_mbs_session_id_build(const smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_SESSION_ID_H */
