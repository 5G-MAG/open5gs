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

#ifndef SMF_MBS_UPF_GROUP_H
#define SMF_MBS_UPF_GROUP_H

#include "context.h"
#include "n4mb-build.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The MB-UPFs of an MBS session (TS 29.571 V19.8.0 clause 5.9.4.6, NOTE 2). Each one has an N4mb session with the same rules,
 * gets the MBS data by its own ingress tunnel address, and serves the NG-RAN nodes of some of the AMFs. */

/* An N4mb Session Establishment Request is not answered yet, the first one or the one of a restoration */
bool smf_mbs_upf_is_pending(const smf_mbs_upf_t *upf);
/* The N4mb session is there and can be modified */
bool smf_mbs_upf_is_ready(const smf_mbs_upf_t *upf);
/* Whether each MB-UPF of the MBS session is ready, or not there any more */
bool smf_mbs_sess_upfs_are_ready(const smf_mbs_sess_t *mbs_sess);
/* Whether some MB-UPF of the MBS session is being established or restored */
bool smf_mbs_sess_upfs_are_pending(const smf_mbs_sess_t *mbs_sess);

/* The N4mb session of an MBS session at the PFCP peer, NULL for none */
smf_mbs_upf_t *smf_mbs_sess_upf_of_node(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *node);

/* The N4mb Session Establishment Request of each MB-UPF, for the MBS Session Create of \p stream */
void smf_mbs_sess_establish_upfs(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream);
/* An N4mb Session Modification Request to each MB-UPF that is ready. Returns how many could not be sent. */
int smf_mbs_sess_modify_upfs(smf_mbs_sess_t *mbs_sess, const smf_n4mb_modification_t *mod);
/* The Apply Action of the FARs to each MB-UPF that is ready */
void smf_mbs_sess_send_apply_actions(smf_mbs_sess_t *mbs_sess);
/* Deletes the N4mb sessions of an MBS session that is released. Returns false when no MB-UPF is waited for. */
bool smf_mbs_sess_delete_upfs(smf_mbs_sess_t *mbs_sess);
/* The MB-UPF serves the MBS session no more, which goes on with the others. One that has not answered its N4mb Session
 * Establishment Request is deleted when it does. */
void smf_mbs_upf_delete(smf_mbs_upf_t *upf);
/* The MB-UPF has answered the N4mb Session Deletion Request, or does not answer it */
void smf_mbs_upf_deleted(smf_mbs_upf_t *upf);

/* Another MBS service area. smf_mbs_sess_add_upfs() asks the MB-UPFs that \p area needs besides those that serve the MBS session,
 * and returns how many they are, -1 when it cannot be served. smf_mbs_upf_added() takes the answer of each one, which does not
 * give it anything to serve: smf_nmbsmf_mbs_session_patch_resume() goes on after the last one or the first refusal. */
int smf_mbs_sess_add_upfs(smf_mbs_sess_t *mbs_sess, const ogs_mbs_service_area_t *area);
void smf_mbs_upf_added(smf_mbs_upf_t *upf, bool accepted);
void smf_mbs_sess_drop_added_upfs(smf_mbs_sess_t *mbs_sess);
/* The MB-UPFs that were added serve the MBS session, and those that its MBS service area does not need leave it. Returns whether
 * an AMF has another MB-UPF; with \p tell_broadcast false the caller sends the ContextUpdate of it. */
bool smf_mbs_sess_serve_area(smf_mbs_sess_t *mbs_sess, bool tell_broadcast);
/* The MB-UPF failed: its TAIs go to the others of the MBS session, or to one or several more. Returns OGS_RETRY when none can
 * serve them, OGS_ERROR when the request to one could not be sent. */
int smf_mbs_upf_replace(smf_mbs_upf_t *upf);
/* The N19mb transport of the MBS session is another one: the SMFs are told */
void smf_mbs_sess_first_upf_changed(smf_mbs_sess_t *mbs_sess);

/* The MB-UPF that serves the NG-RAN nodes of an AMF, the first one when \p amf_instance_id is NULL or not known */
smf_mbs_upf_t *smf_mbs_sess_upf_of_amf(const smf_mbs_sess_t *mbs_sess, const char *amf_instance_id);
/* The MB-UPF that serves an NG-RAN node of a multicast MBS session */
smf_mbs_upf_t *smf_mbs_sess_upf_of_ran(const smf_mbs_sess_t *mbs_sess, const char *ran_id);
/* The MB-UPFs or what is known of the AMFs changed: each AMF and each DL tunnel gets its MB-UPF, and those that had another one
 * are told. With \p tell_broadcast false the caller sends the ContextUpdate. Returns whether an AMF has another one. */
bool smf_mbs_sess_assign_upfs(smf_mbs_sess_t *mbs_sess, bool tell_broadcast);
/* The MB-UPF has other addresses: the AMFs that it serves are told */
void smf_mbs_upf_tell_amfs(smf_mbs_upf_t *upf);
/* The AMF instance that holds the broadcast context \p amf is known now, or is another one */
void smf_mbs_sess_amf_known(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);
/* Asks the NRF for the AMFs of a multicast MBS session with several MB-UPFs, to know which TAIs they serve */
void smf_mbs_sess_discover_amfs(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_UPF_GROUP_H */
