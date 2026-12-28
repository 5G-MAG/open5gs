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
/* The MB-UPF has answered the N4mb Session Deletion Request, or does not answer it */
void smf_mbs_upf_deleted(smf_mbs_upf_t *upf);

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
