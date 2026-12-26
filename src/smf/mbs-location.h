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

#ifndef SMF_MBS_LOCATION_H
#define SMF_MBS_LOCATION_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Where the UE of a PDU session is with respect to the MBS service area of a local MBS session, or to those of the parts of a
 * location dependent one (TS 23.247 V19.3.0 clause 7.2.4): from the User Location Information that the AMF gives, and from the
 * Area Of Interest that the SMF subscribes to at the AMF (Namf_EventExposure, TS 29.518 V19.8.0 clause 5.3).
 */

/* The AMF is subscribed to for the MBS sessions with an area that the PDU session joined, and for no other */
void smf_mbs_location_update(smf_sess_t *sess);
/* The area of \p mbs_sess has changed, or it is a part that a location dependent MBS session did not have */
void smf_mbs_location_area_changed(smf_mbs_sess_t *mbs_sess);
/* The AMF gave the location of the UE (that of \p sess). Returns whether the UE is in another part, or in or out of an area.
 * What the UE, the NG-RAN and the UPF have of the MBS sessions is brought to it by smf_mbs_individual_update(). */
bool smf_mbs_location_follow(smf_sess_t *sess);
/* Frees what the SMF holds; the AMF is told by smf_mbs_location_unsubscribe_all() (context.h), when the PDU session is released */
void smf_mbs_location_remove_all(smf_sess_t *sess);
/* SMF_EVT_MBS_LOCATION_TIMER */
void smf_mbs_location_timer_expired(ogs_pool_id_t sess_id);

ogs_sbi_request_t *smf_mbs_location_build_subscribe(smf_sess_t *sess, void *data);
/* The answer to the subscription \p correlation_id, whose PDU session may be gone (\p sess NULL); \p recvmsg is NULL without
 * answer */
void smf_mbs_location_subscribe_answered(smf_sess_t *sess, uint32_t correlation_id, ogs_sbi_message_t *recvmsg);
void smf_mbs_location_handle_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_LOCATION_H */
