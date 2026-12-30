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

#ifndef SMF_MBS_AMF_H
#define SMF_MBS_AMF_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The AMFs of a broadcast MBS session. TS 23.247 V19.3.0 clause 7.3.1: "The MB-SMF may use NRF to discover the AMF(s) supporting
 * MBS based on the MBS service area and select the appropriate one(s)." */

/* Discovers AMFs and sends a ContextCreate to those that are needed for the TAIs of the MBS service area without an AMF.
 * Returns OGS_OK when the discovery or a Create was sent. */
int smf_mbs_sess_create_contexts(smf_mbs_sess_t *mbs_sess);

/* Whether the discovery, or a Create, of the session has no answer yet */
bool smf_mbs_sess_awaits_amf(const smf_mbs_sess_t *mbs_sess);

/* Whether the AMF instance has a context of the session, or is asked for one */
bool smf_mbs_sess_has_amf(const smf_mbs_sess_t *mbs_sess, const char *nf_instance_id);

/* Whether each TAI of the MBS service area has an AMF among those of the session */
bool smf_mbs_sess_area_has_amfs(smf_mbs_sess_t *mbs_sess);

/* The MBS service area is another one: the AMFs that serve none of its TAIs release their context, the others get the
 * ContextUpdate and new AMFs a ContextCreate */
void smf_mbs_sess_area_changed(smf_mbs_sess_t *mbs_sess, bool n2_info_changed);

/* The AMF answered its ContextCreate and gave the reference of its context. Returns false when it is not needed any more, as the MBS
 * session is being released or the AMF serves no TAI of the area that it has by now: it releases the context then. */
bool smf_mbs_sess_keeps_context(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);

/* The answer \p message to a ContextCreate for which nobody waits any more: the AMF releases the context when its MBS session is
 * gone */
void smf_mbs_release_context_without_session(const ogs_sbi_message_t *message);

/* The ContextRelease of an AMF was answered, or nobody will: \p amf is freed. If its TAIs are in the MBS service area again, an AMF is
 * asked for a context for them. */
void smf_mbs_sess_amf_left(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);

/* An AMF registered in the NRF: the sessions with a TAI that no AMF served ask again */
void smf_mbs_amf_registered(void);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_AMF_H */
