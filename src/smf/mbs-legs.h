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

#ifndef SMF_MBS_LEGS_H
#define SMF_MBS_LEGS_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MB-UPFs of an MBS session. A single MB-UPF may serve a small part of the MBS service area only; the MB-SMF then has the MB-UPFs
 * that together serve it (smf_mbs_sess_select_upf_cover()), each with an N4mb session of its own, its own ingress tunnel address and
 * its own N3mb tunnel. The MB-UPF the session was set up with is in the fields of smf_mbs_sess_t that name the N4mb session; each of the
 * others is a leg (smf_mbs_leg_t), and the PFCP rules of the session are given to every one of them.
 * Basis: 3GPP TS 29.571 V19.8.0, clause 5.9.4.6.
 */

/* The legs of a session whose MB-UPF has been selected: one for each MB-UPF of the set that is not the one the session has. Returns
 * how many it made. A session whose MB-UPF serves the whole MBS service area, or has none, has no leg. */
int smf_mbs_sess_legs_setup(smf_mbs_sess_t *mbs_sess);

/* Releases the legs (with their SEIDs); a leg swapped in is swapped out first */
void smf_mbs_sess_legs_final(smf_mbs_sess_t *mbs_sess);

/* The N4mb sessions of the session: its own and the legs' */
int smf_mbs_sess_num_n4mb(const smf_mbs_sess_t *mbs_sess);

/* The leg whose SMF N4mb SEID is \p seid, NULL for none (the session's own SEID included) */
smf_mbs_leg_t *smf_mbs_sess_leg_find_by_seid(smf_mbs_sess_t *mbs_sess, uint64_t seid);

/* The leg that serves \p tai, NULL when the MB-UPF of the session itself does (or no part does) */
smf_mbs_leg_t *smf_mbs_sess_leg_of_tai(const smf_mbs_sess_t *mbs_sess, const ogs_5gs_tai_t *tai);

/* The leg that serves the tracking areas of the NF service consumer (an AMF or an SMF) whose NF instance ID is \p nf_instance_id: the
 * TAIs that its NF profile names. NULL when the MB-UPF of the session itself is the one to use: the consumer is not known (its profile
 * is not in this NF), its profile names no TAI, or none of them is served by a leg. */
smf_mbs_leg_t *smf_mbs_sess_leg_of_consumer(const smf_mbs_sess_t *mbs_sess, const char *nf_instance_id);

/* Swaps in the leg of the consumer (smf_mbs_sess_leg_of_consumer()) when it has one and no leg is in hand, and returns it; the caller puts
 * the session back with smf_mbs_sess_leg_leave() when the return value is not NULL. */
smf_mbs_leg_t *smf_mbs_sess_leg_enter_for_consumer(smf_mbs_sess_t *mbs_sess, const char *nf_instance_id);

/* Swaps the N4mb state of \p leg into the fields of the session, and back: between the two the code of the N4mb session of the session
 * (its builders and its handlers) works on the MB-UPF of the leg. The session's own state is in the leg meanwhile. */
void smf_mbs_sess_leg_enter(smf_mbs_sess_t *mbs_sess, smf_mbs_leg_t *leg);
void smf_mbs_sess_leg_leave(smf_mbs_sess_t *mbs_sess);

/*
 * The MB-UPFs are numbered: 0 is the session's own, n is the n-th leg. The N3mb DL tunnels (smf_mbs_dl_tunnel_t) and the changes of them
 * (smf_mbs_tunnel_change_t) name the MB-UPF that sends to them.
 */
/* The number of the MB-UPF of \p leg (NULL: the session's own, 0) */
int smf_mbs_sess_mb_upf_of_leg(const smf_mbs_sess_t *mbs_sess, const smf_mbs_leg_t *leg);
/* The number of the MB-UPF that is in hand (see smf_mbs_sess_leg_enter()) */
int smf_mbs_sess_mb_upf_in_hand(const smf_mbs_sess_t *mbs_sess);
/* The leg of the MB-UPF number \p mb_upf; NULL for 0 (the session's own) and for a number the session has no leg for */
smf_mbs_leg_t *smf_mbs_sess_leg_of_mb_upf(const smf_mbs_sess_t *mbs_sess, int mb_upf);
/* The number of the MB-UPF that serves the NG-RAN nodes of the AMF entry \p amf: that of the tracking area it was discovered for; 0 when
 * there is none */
int smf_mbs_sess_mb_upf_of_amf(const smf_mbs_sess_t *mbs_sess, const smf_mbs_amf_t *amf);
/* The PFCP node of the MB-UPF number \p mb_upf (whatever is in hand) */
ogs_pfcp_node_t *smf_mbs_sess_mb_upf_pfcp_node(const smf_mbs_sess_t *mbs_sess, int mb_upf);
/* The numbers of the MB-UPFs of the session whose PFCP node is \p node go to \p mb_upfs (room for \p max); returns how many there are */
int smf_mbs_sess_mb_upfs_on_node(const smf_mbs_sess_t *mbs_sess, const ogs_pfcp_node_t *node, int *mb_upfs, int max);
/* Puts the MB-UPF number \p mb_upf in hand (the one in hand goes out first); returns the number of the one that was in hand, to be put
 * back with the same function */
int smf_mbs_sess_mb_upf_switch(smf_mbs_sess_t *mbs_sess, int mb_upf);
/* Whether the PFCP session of any of the MB-UPFs of the session is being restored */
bool smf_mbs_sess_restoring_any(const smf_mbs_sess_t *mbs_sess);
/* Whether an MB-UPF of the session has not given the UP F-SEID of its N4mb session yet: the Create has not sent the N4mb Session
 * Establishment Request, or waits for its answer, or the session is being restored there. Such a session cannot be deleted at that
 * MB-UPF (a PFCP Session Deletion Request has the F-SEID of the session in its header). */
bool smf_mbs_sess_awaiting_up_f_seid(const smf_mbs_sess_t *mbs_sess);

/* Calls \p fn for the session as it is with its own MB-UPF, and for each leg swapped in; whatever is swapped in when it is called is put
 * back. A leg that the MB-UPF holds no session of (it has not answered the establishment) is not given to \p fn when \p established_only. */
typedef void (*smf_mbs_n4mb_fn)(smf_mbs_sess_t *mbs_sess, void *data);
void smf_mbs_sess_n4mb_foreach(smf_mbs_sess_t *mbs_sess, bool established_only, smf_mbs_n4mb_fn fn, void *data);

/* The scope of the handling of a PFCP message of the N4mb session with the SMF SEID \p seid: the leg of that SEID is swapped in, and
 * out at the end (the session may be gone by then: it is found again). */
typedef struct smf_mbs_leg_scope_s {
    ogs_pool_id_t mbs_sess_id;
    bool entered;
} smf_mbs_leg_scope_t;
void smf_mbs_leg_scope_begin(smf_mbs_leg_scope_t *scope, smf_mbs_sess_t *mbs_sess, uint64_t seid);
void smf_mbs_leg_scope_end(smf_mbs_leg_scope_t *scope);

/* The ingress tunnel addresses of the session, its own first and then those of the legs, each as far as the MB-UPF has given it: up to
 * \p max of them go to \p addrs (owned by the session). Returns how many there are. */
int smf_mbs_sess_ingress_tun_addrs(const smf_mbs_sess_t *mbs_sess, ogs_sockaddr_t **addrs, int max);

/* The ingressTunAddr of the MbsSession and of an event report: a TunnelAddress for each of those; NULL when there is none. */
OpenAPI_list_t *smf_mbs_sess_build_ingress_tun_addr_list(const smf_mbs_sess_t *mbs_sess);

/*
 * The answers of the MB-UPFs to the N4mb Session Establishment Requests of a Create. The consumer is answered once: with the success when
 * every MB-UPF has answered with one, with the error of the first that did not. An MB-UPF that accepted the request of a Create that
 * failed holds a session nobody uses: when the last answer is in, the sessions are deleted.
 */
/* \p stream is the consumer of the Create; the number of the answers due is the number of N4mb sessions of the session */
void smf_mbs_sess_est_begin(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream);
/* The Create is a multi-MB-UPF one: it was begun with est_begin() */
bool smf_mbs_sess_est_is_open(const smf_mbs_sess_t *mbs_sess);
/* One MB-UPF accepted the request: true when the consumer is to be answered now with the success (all have answered, none failed) */
bool smf_mbs_sess_est_succeeded(smf_mbs_sess_t *mbs_sess);
/* One MB-UPF did not accept it, or did not answer; whoever tells it has told the consumer, if it was still waiting. The sessions the
 * MB-UPFs hold are deleted, and the session released, when the last answer is in. */
void smf_mbs_sess_est_failed(smf_mbs_sess_t *mbs_sess);
/* The consumer of the Create, once: NULL when it was answered already (or is gone) */
ogs_sbi_stream_t *smf_mbs_sess_est_take_stream(smf_mbs_sess_t *mbs_sess);

/* The MB-UPF \p node restarted: the broadcast MBS sessions that have an N4mb session at it, the session's own or a leg's, are restored
 * there (smf_mbs_sess_restore_n4mb()), one request for each; the others that have one (a multicast one) are released. Returns the number
 * of restorations sent. */
int smf_mbs_node_restarted(ogs_pfcp_node_t *node);

/* One N4mb Session Deletion Response is in: true when it was the last of those that were due, and the session is to be released */
bool smf_mbs_sess_del_answered(smf_mbs_sess_t *mbs_sess);

/*
 * The MB-UPFs of the session follow its MBS service area when an Update changes it.
 * Basis: TS 23.247 V19.3.0 clause 7.1.3: "The selection and reselection of the MB-UPF are performed by the MB-SMF by considering MB-UPF
 * deployment. For the local Broadcast/Multicast MBS session and location dependent MBS session, the service area is taken into consideration
 * for MB-UPF selection."
 */
/* The MB-UPFs that the MBS service area \p area (that an Update asks for, and the session does not have yet) needs besides the session's own and
 * its legs' are taken as legs, each asked to establish an N4mb session at once. Returns how many requests are on their way (smf_mbs_sess_add_answered()
 * has the answers), 0 when the session has the MB-UPFs it needs, -1 when a request could not be sent and none is on its way. */
int smf_mbs_sess_legs_add_for_area(smf_mbs_sess_t *mbs_sess, const ogs_mbs_service_area_t *area);
/* Whether the MB-UPF that is in hand is one that an Update asked to establish its N4mb session (and waits for the answer of), or one whose N4mb
 * session is being deleted because it serves nothing of the MBS service area */
bool smf_mbs_sess_leg_is_added(const smf_mbs_sess_t *mbs_sess);
bool smf_mbs_sess_leg_is_releasing(const smf_mbs_sess_t *mbs_sess);
/* The MB-UPF in hand (smf_mbs_sess_leg_is_added()) has answered the establishment, \p accepted or not. With the last answer the leg goes out of
 * hand and the Update goes on (smf_nmbsmf_mbs_session_patch_resume()); when one was not accepted the legs that the Update added are released. */
void smf_mbs_sess_add_answered(smf_mbs_sess_t *mbs_sess, bool accepted);
/* The Update that added MB-UPFs has been applied or refused, with the MBS service area the session has now: each MB-UPF keeps the tracking areas
 * that the selection gives it, and one that serves none has its N4mb session deleted. Returns whether the MB-UPFs (those that the Update
 * added are new ones) or their tracking areas changed. */
bool smf_mbs_sess_legs_reselect(smf_mbs_sess_t *mbs_sess);
/* The N4mb session of the MB-UPF in hand (smf_mbs_sess_leg_is_releasing()) is deleted, or its deletion did not answer: the leg goes */
void smf_mbs_sess_leg_released(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_LEGS_H */
