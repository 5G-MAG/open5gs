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

#ifndef SMF_MBS_SUBSC_COPY_H
#define SMF_MBS_SUBSC_COPY_H

#include "context.h"
#include "event.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The multicast MBS sessions of other MB-SMFs, in the SMF of a UE that joins (TS 23.247 V19.3.0 clause 7.2.1.3 steps 2 and
 * 3): their MB-SMF is discovered, their context is subscribed to, and a copy of it is kept up to date while a UE is joined.
 * A copy is an smf_mbs_sess_t with a context_copy_id, one for each MBS service area of a location dependent session, that
 * the joins find as they find a session of this MB-SMF. */

/* \p e, an SMF_EVT_5GSM_MESSAGE, has a PDU SESSION ESTABLISHMENT REQUEST or a PDU SESSION MODIFICATION REQUEST that joins
 * MBS sessions the SMF has no context of: they are asked for, and the event is sent again once they are answered. Returns
 * whether the message was taken. */
bool smf_mbs_context_copy_wait(smf_event_t *e);

/* A PDU session joined or left the MBS session: without joined PDU sessions the copy ends (clause 7.2.2.2 step 12) */
void smf_mbs_context_copy_joins_changed(smf_mbs_sess_t *mbs_sess);

/* SMF_EVT_MBS_CONTEXT_COPY_TIMER */
void smf_mbs_context_copy_timeout(uint32_t copy_id);

/* Nmbsmf_MBSSession ContextStatusNotify of the MB-SMF */
void smf_nmbsmf_handle_context_status_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* The NF Instance ID of the MB-SMF of a copy; NULL for a session of this MB-SMF */
const char *smf_mbs_context_copy_mb_smf_id(const smf_mbs_sess_t *mbs_sess);

void smf_mbs_context_copy_final(void);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_SUBSC_COPY_H */
