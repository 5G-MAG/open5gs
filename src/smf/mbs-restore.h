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

#ifndef SMF_MBS_RESTORE_H
#define SMF_MBS_RESTORE_H

#include "context.h"
#include "namf-build.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What the MB-SMF does when the AMF reports an NG-RAN event of a Broadcast MBS session in the operationEvents of a
 * Namf_MBSBroadcast_ContextStatusNotify (TS 29.518 V18.14.0 table 6.5.6.2.8-1, opEventType "NG_RAN_EVENT", with the
 * ngranFailureEventList of table 6.5.6.2.9-1), the Broadcast MBS session restoration of TS 23.527 V18.6.0 clauses
 * 8.3.2.3 and 8.3.3.
 *
 * [Not implemented] Jaime (UPV): an MB-SMF set (TS 29.244 V19.6.0 clause 5.22), in which another MB-SMF takes over the PFCP
 * and MBS sessions of the one that failed. It needs the contexts in a storage that all the MB-SMFs of the set share (a UDSF),
 * and there is none. A peer that belongs to a set is still served: an SMF that takes over from another of its set modifies
 * the subscription to the context, and an AMF does it with the AMF_CHANGE event below. */

/* The NG-RAN node an event is about, when the session is to be started in it again with a Namf_MBSBroadcast
 * ContextUpdate carrying its NG-RAN ID in the ranIdList. */
typedef struct smf_mbs_ngran_restore_s {
    bool restore;
    bool restore_later;     /* after the operator's time (smf_mbs_sess_schedule_ngran_restoration()) */
    char *ran_id;       /* GlobalRanNodeId as JSON text, owned by the caller (ogs_free) once restore is set */
} smf_mbs_ngran_restore_t;

/* Takes in one ngranFailureEvent:
 *  - NG_RAN_RESTART_OR_START (cl. 8.3.2.3 steps 5 and 6): the NG-RAN DL tunnel is taken away (recorded in
 *    \p changes, for smf_mbs_sess_send_tunnel_changes()), and the session is to be restored in that NG-RAN;
 *  - NG_RAN_FAILURE_WITHOUT_RESTART (cl. 8.3.3 step 5): the NG-RAN DL tunnel is taken away, nothing else;
 *  - NG_RAN_REQUIRED_RELEASE (TS 29.518 cl. 5.6.2.5): the session may be restored in that NG-RAN after the operator's
 *    time (restore_later, ran_id set, owned by the caller);
 *  - the other indications ask nothing of the MB-SMF in the clauses read.
 * \p changes is appended to (it is not cleared). Returns the number of DL tunnels taken away. */
int smf_mbs_sess_take_ngran_failure_event(smf_mbs_sess_t *mbs_sess, const OpenAPI_ngran_failure_event_t *event,
        smf_mbs_tunnel_changes_t *changes, smf_mbs_ngran_restore_t *restore);

/* Takes in an operation event of the type AMF_CHANGE reported by the AMF of the entry \p amf: another AMF of the AMF set
 * has taken over the broadcast MBS session context, and every later request about the context goes to it (the entry is
 * bound to the instance named in amfId; the mbsContextRef is kept, no attribute of the notification carries another).
 * Returns true when the entry now names that instance; false, with the entry as it was, when there is no entry or the
 * event has no amfId. */
bool smf_mbs_sess_take_amf_change_event(smf_mbs_amf_t *amf, const OpenAPI_operation_event_t *event);

/* The restoration of a broadcast MBS session in an NG-RAN that required its release, waiting for the operator's time
 * (smf.ngranRestoreDelay). TS 29.518 V18.14.0 clause 5.6.2.5: the AMF may report the release in an "NG_RAN_EVENT" with
 * the ngranFailureEvent of each NG-RAN that requested it, and "Upon receiving such a notification, per local policies,
 * the MB-SMF may attempt to re-establish the MBS session after some operator configurable time in these NG-RANs by
 * performing the Broadcast MBS session restoration by MB-SMF procedure specified in clause 8.3.2.3 of TS 23.527". */
typedef struct smf_mbs_ngran_restoration_s {
    ogs_lnode_t lnode;
    ogs_timer_t *timer;
    ogs_pool_id_t mbs_sess_id;
    uint32_t amf_id;            /* the entry of the AMF that reported the release */
    char *ran_id;               /* GlobalRanNodeId as JSON text */
} smf_mbs_ngran_restoration_t;

/* Waits the configured time before the NG-RAN \p ran_id gets the session again through \p amf. Returns 1 when it is
 * scheduled, 0 when it is not: no time is configured, or the same restoration is already waiting. */
int smf_mbs_sess_schedule_ngran_restoration(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, const char *ran_id);

/* The time has elapsed (the event SMF_EVT_MBS_NGRAN_RESTORE): the session is restored in the NG-RAN if it and the
 * AMF's context are still there. Frees \p restoration. */
void smf_mbs_ngran_restoration_expired(smf_mbs_ngran_restoration_t *restoration);

/* The restoration after an AMF failure, TS 23.527 V18.6.0 cl. 8.3.2.4 ("Selecting an alternative AMF for a Broadcast MBS
 * Session at AMF failure"): "the MB-SMF detects that the AMF1 has failed ... via notifications from the NRF for the NF
 * Status Change". The context of a session is bound to the AMF instance that created it. When that instance leaves the
 * NRF, the MB-SMF drops its entry and creates the context again (a Namf_MBSBroadcast ContextCreate, which an AMF of the
 * set answers); a session whose Create found no AMF stays pending until an AMF registers. */

/* The AMF instance \p nf_instance_id left the NRF: every context bound to it is dropped and created again, at once when
 * another AMF is registered and otherwise when one registers. Returns the number of sessions that lost a context. */
int smf_mbs_amf_instance_lost(const char *nf_instance_id);

/* The wait of smf.mbsAmfChangeWait for an AMF of an AMF set that failed: meanwhile another AMF of the set can tell with an
 * AMF_CHANGE that it has a context (TS 23.527 V19.5.0 clause 8.3.2.4, alternative A). At its end (the event
 * SMF_EVT_MBS_AMF_CHANGE_WAIT) the contexts that no AMF took are given to one (alternative B), unless the AMF is back. */
typedef struct smf_mbs_amf_change_s smf_mbs_amf_change_t;
#define SMF_MBS_MAX_AMF_CHANGE_WAIT 3600
void smf_mbs_amf_change_expired(smf_mbs_amf_change_t *change);
void smf_mbs_amf_change_final(void);

/* When an AMF starts again, the contexts it had before are created again (ogs_sbi_restart_set_cb()) */
void smf_mbs_nf_restarted(ogs_sbi_nf_instance_t *nf_instance);

/* The restoration after an AMF failure when the AMF is in an AMF set (TS 29.518 V18.14.0 cl. 5.6.2.3: "During a
 * restoration procedure upon an AMF failure without restart, for an AMF deployed in an AMF set, the MB-SMF may set the
 * noNgapSignallingInd IE to "true" when the MB-SMF detects the original AMF has failed and then selects an alternative
 * AMF to take over the MBS session but without a need to trigger any NGAP signalling towards NG-RANs"): when the failed
 * instance had a context, its AMF set is known and another registered AMF of the set exists, the context is not created
 * again: a ContextUpdate with noNgapSignallingInd true (and the service area and the N2 container) goes to that AMF, with
 * the mbsContextRef of the context. Otherwise, and when that Update cannot be sent, the Create above is used. */

/* The AMF set of an instance (known false when the instance is not an AMF known to this MB-SMF) and an alternative
 * registered AMF instance of the set other than \p not_instance_id (NULL: none), without a context of \p mbs_sess if that is
 * given, replaceable for a test that has no NRF (NULL: the real ones). */
void smf_mbs_set_amf_set_lookup(bool (*set_of)(const char *, smf_mbs_amf_set_t *),
        const char *(*alternative)(const smf_mbs_amf_set_t *, const char *not_instance_id, const smf_mbs_sess_t *mbs_sess));

/* The two above */
bool smf_mbs_amf_set_of(const char *nf_instance_id, smf_mbs_amf_set_t *set);
const char *smf_mbs_alternative_amf(const smf_mbs_amf_set_t *set, const char *not_instance_id,
        const smf_mbs_sess_t *mbs_sess);

/* Whether two AMF instances are in the same AMF set: both known, the same amfSetId and amfRegionId, and the same PLMN
 * when both profiles give one. */
bool smf_mbs_amf_set_equal(const smf_mbs_amf_set_t *a, const smf_mbs_amf_set_t *b);

/* Reads the AMF set of the instance the entry \p amf is bound to (while the NF profile is still known). */
void smf_mbs_amf_note_set(smf_mbs_amf_t *amf);

/* Whether the answer of a ContextUpdate, or its lack, is about a hand over of the entry \p amf to an AMF that does not have the
 * context any more, as another one took it. True once. */
bool smf_mbs_amf_takeover_is_overtaken(smf_mbs_amf_t *amf);

/* The AMF of the entry \p amf answered the ContextUpdate that handed the context to it: \p accepted (200 or 204) ends
 * the hand over; otherwise the entry is dropped and the context created again, as for a 404. No effect when no hand over
 * of the entry is waiting for its answer. */
void smf_mbs_amf_takeover_answered(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, bool accepted);

/* An AMF registered, or the previous Create was answered: the first session that waits for a context sends its
 * ContextCreate, unless one is already waiting for its answer. Returns the number sent (0 or 1). */
int smf_mbs_create_pending_contexts(void);

/* The wait before a session that waits for its context asks again (smf.mbsContextRetryDelay). Returns false, with
 * nothing scheduled, when no delay is configured. */
bool smf_mbs_schedule_context_retry(void);
bool smf_mbs_context_retry_scheduled(void);

/* Gives the timer of that wait back, when the SMF ends */
void smf_mbs_context_retry_final(void);

/* The wait is over (the event SMF_EVT_MBS_CONTEXT_RETRY). */
void smf_mbs_context_retry_expired(void);

/* An AMF refused the ContextCreate of a session that waits for its context. */
void smf_mbs_context_create_failed(smf_mbs_sess_t *mbs_sess);

/* The first broadcast context of a session, once the MB-UPF set it up: until an AMF answers it, the session waits for
 * its context as after the loss of an AMF, so that a Create refused, unanswered or not sent is asked again. */
int smf_mbs_create_first_context(smf_mbs_sess_t *mbs_sess);

/* A request to an AMF about the context of \p mbs_sess got no answer within the SBI client wait time. \p amf is the
 * entry of the request, or NULL. A Create that nothing answered drops its entry; a session that waits for its context
 * sends its ContextCreate again. */
void smf_mbs_namf_request_timed_out(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);

/* The AMF of \p amf answered a request about its context with 404: when the entry is bound to an AMF instance the
 * context is gone from it, the entry is dropped and the context is created again; an entry not bound to an instance is
 * kept, as a 404 from an unknown AMF says nothing. Returns OGS_OK, or OGS_ERROR when the Create could not be sent. */
int smf_mbs_amf_context_lost(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf);

/* Whether an AMF is registered, replaceable for a test that has no NRF (NULL: the real one) */
void smf_mbs_set_amf_available_check(bool (*check)(void));

/* The ContextCreate sender, replaceable for a test that has no SBI (NULL: the real one) */
void smf_mbs_set_context_create_sender(int (*sender)(smf_mbs_sess_t *));

/* The number of restorations waiting; and dropping all of them (shut-down) */
int smf_mbs_ngran_restorations_pending(void);
smf_mbs_ngran_restoration_t *smf_mbs_ngran_restoration_first(void);
void smf_mbs_ngran_restoration_remove_all(void);

/* A Namf_MBSBroadcast ContextUpdate to \p amf for the NG-RAN \p ran_id (the text is copied), cl. 8.3.2.3 step 6.
 * Returns OGS_OK when the request was handed to the SBI. */
int smf_mbs_sess_send_ngran_restoration(smf_mbs_sess_t *mbs_sess, smf_mbs_amf_t *amf, const char *ran_id);

/* The N3mb path failure (TS 23.527 V18.6.0 clause 8.5): the MB-UPF reports a user plane path failure in a PFCP Node
 * Report Request, with the IP address of the remote GTP-U peer in the Remote GTP-U Peer IE (TS 29.244 V18.10.0
 * clause 8.2.70). The MB-SMF determines the NG-RAN affected "based on the IP address of the remote GTP-U peer". */

/* The address of a Remote GTP-U Peer IE (octet 5: flags V6 bit 1, V4 bit 2, DI bit 3, NI bit 4, RTS bit 5; then the
 * IPv4 and IPv6 addresses when flagged). Returns false when it carries no address or is too short. */
bool smf_mbs_decode_remote_gtp_u_peer(const uint8_t *data, int len, ogs_ip_t *peer);

/* Whether any MBS session uses \p node for its N4mb PFCP session */
bool smf_mbs_node_has_sessions(ogs_pfcp_node_t *node);

/* Replaces the sender of the ContextUpdates of the N3mb path failure (NULL: the SBI one), for tests */
void smf_mbs_set_context_update_sender(int (*sender)(smf_mbs_sess_t *, smf_namf_context_update_param_t *));

/* TS 23.527 V19.5.0 clause 8.5 step 3: for each broadcast MBS session of \p node that has DL tunnels ending at \p peer, a
 * Namf_MBSBroadcast ContextUpdate with the NG-RAN IDs of their NG-RAN nodes and an N3mb path failure indication goes to the
 * AMF that gave the tunnels. For a multicast one the MB-UPF is asked to remove the tunnel (clause 8.3.4 step 7) and the
 * NG-RAN is told of the failure (clause 8.6 step 4). Returns the number of requests sent, of a multicast session those to the
 * MB-UPF. */
int smf_mbs_node_report_path_failure(ogs_pfcp_node_t *node, const ogs_ip_t *peer);

/* The MB-UPF got a GTP-U Error Indication for the DL tunnel at \p addr with \p teid (TS 23.527 V19.5.0 clauses 8.3.2.3 and
 * 8.3.4): the tunnel is taken away from the MB-UPF. A broadcast MBS session is started again in its NG-RAN nodes, and the
 * NG-RAN node of a multicast one is forgotten. Returns the number of nodes that had the tunnel. */
int smf_mbs_upf_take_error_indication(smf_mbs_upf_t *upf, const ogs_ip_t *addr, uint32_t teid);

/* The restoration of the PFCP sessions of the MBS sessions of an MB-UPF that restarted.
 * TS 23.527 V19.5.0 clause 8.2.2: “Immediately after the re-establishment of a PFCP association between the MB-SMF and the MB-UPF,
 * the MB-SMF may start restoring the PFCP sessions of the affected MBS sessions in the MB-UPF, by following PFCP
 * requirements for establishing a PFCP session over N4mb as specified in clause 5.34.2 of 3GPP TS 29.244 [4], with
 * the following modifications” (the MBS RESTI flag, the LL SSM and C-TEID, the ingress tunnel of the session, see
 * smf_n4mb_build_session_establishment_request()). Sends the N4mb Session Establishment Request of \p mbs_sess.
 * Returns OGS_OK when it was sent. */
int smf_mbs_sess_restore_n4mb(smf_mbs_upf_t *upf);

/* The MB-UPF answered the restoration request, or the establishment at an alternative MB-UPF. A refusal for "PFCP session
 * restoration failure due to requested resource not available" makes it a session of an alternative MB-UPF, or of the same one
 * with new addresses (clause 8.2.2), and any other one releases it. Returns true when the session was restored. */
bool smf_mbs_sess_restoration_response(smf_mbs_upf_t *upf, uint8_t cause);

/* The MB-UPF \p failed without restart (no PFCP heartbeat answer, TS 23.527 V18.6.0 clause 8.1A: "an MB-SMF and
 * MB-UPF shall utilize the PFCP Heartbeat Request and Heartbeat Response messages to detect a peer PFCP entity
 * failure or restart"). Clause 8.2.3: "the MB-SMF may restore the MBS sessions that were served by the failed MB-UPF by
 * selecting an alternative MB-UPF and by restoring the PFCP sessions of the MBS sessions in the alternative
 * MB-UPF". Each session of the node moves to an alternative: another associated PFCP peer, taken as the
 * MB-SMF takes it for a new session (the next one of the peer list). A session with no alternative stays where it
 * is. Returns the number of sessions whose establishment at an alternative was sent. */
int smf_mbs_node_failed(ogs_pfcp_node_t *failed);

/* Sends the establishment of \p mbs_sess to \p alternative. The LL SSM, the C-TEID and the N3mb address of the failed
 * MB-UPF are forgotten: the alternative assigns new ones. */
int smf_mbs_sess_relocate_n4mb(smf_mbs_upf_t *upf, ogs_pfcp_node_t *alternative);

/* The MBS session is lost with the MB-UPF (no restoration, or it failed): the subscribers are told the broadcast has
 * ended, every AMF is told to release its context, and the session is released. */
void smf_mbs_sess_release_lost(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_RESTORE_H */
