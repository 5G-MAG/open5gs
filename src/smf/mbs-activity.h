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
#include "n4mb-build.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Activation and deactivation of a multicast MBS session that the MB-UPF triggers, TS 29.244 V19.6.0 clause 5.34.2.4:
 * "At deactivation of a Multicast MBS Session, e.g. triggered by receiving an user plane inactivity report from the
 * MB-UPF, or by receiving an MBS session deactivation request from the AF, the MB-SMF shall send a PFCP Session
 * Modification Request message to request the MB-UPF: to stop forwarding the MBS session data and: to report the
 * receipt of subsequent DL MBS session data, by setting the Apply Action IE from "FSSM and/or MBSU" to "BUFF and NOCP"
 * in the FAR of the PFCP session corresponding to the MBS session, if the activation of the MBS session is to be
 * triggered upon receiving DL data report from the MB-UPF; or to change the Apply Action IE from "FSSM and/or MBSU" to
 * "DROP" or "BUFF" in the FAR of the PFCP session corresponding to the MBS session, if the deactivation is requested by
 * the AF". At the (re)activation "optionally including a User Plane Inactivity Timer IE to provision or update the user
 * plane inactivity timer to request the MB-UPF to report user plane inactivity, if the deactivation of the MBS session
 * is to be triggered upon user plane inactivity report from the MB-UPF." */

/* The configuration smf.mbsUserPlaneInactivityTimer: \p seconds is the text of the key (NULL when absent: the MB-SMF does
 * not provision the timer, so no inactivity report comes and the session is deactivated by the AF only). Returns false,
 * changing nothing, when it is not a number of seconds that the Unsigned32 of the User Plane Inactivity Timer IE (clause
 * 8.2.83) holds and that is not zero ("The timer value "0" shall be interpreted as an indication that user plane
 * inactivity detection and reporting is stopped."). No clause names a value (rule 12): it is the operator's. */
bool smf_mbs_up_inactivity_configure(const char *seconds);

/*
 * The configuration smf.mbsDeleteFteidsOnDeactivation (off by default): the MB-SMF stores the N3mb and N19mb DL F-TEIDs and "does not want to
 * keep these F-TEIDs in the MB-UPF when the MBS session is deactivated" when the operator says so (no clause names what decides it, rule 12).
 * Then the Session Modification Request that deactivates the session sets the DETEID flag, and the one that activates it again provisions
 * every stored tunnel. Without it the MB-UPF keeps the F-TEIDs.
 * Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.2.4.
 */
void smf_mbs_activity_delete_fteids_configure(bool on);

/* What the Session Modification Request that deactivates the session carries (the Apply Action of the FARs, and the DETEID flag when the
 * operator wants the F-TEIDs deleted and the MB-SMF stores some that the MB-UPF has not been told to delete yet; the session remembers
 * that they are gone, mbs_sess->dl_fteids_deleted). */
void smf_mbs_sess_deactivation_modification(smf_mbs_sess_t *mbs_sess, smf_n4mb_modification_t *mod);

/* The Session Modification Requests that activate the session again: the first has the Apply Action and the User Plane Inactivity Timer,
 * and, when the F-TEIDs were deleted at the deactivation, the stored tunnels in the Add MBS Unicast Parameters (at most
 * SMF_N4MB_MAX_UNICAST_PARAMS in a request, the rest in the ones that follow). Returns the number of requests put at \p mods (at most
 * \p max); the tunnels are provisioned once. */
int smf_mbs_sess_reactivation_modifications(smf_mbs_sess_t *mbs_sess, smf_n4mb_modification_t *mods, int max);

/* The operator's timer; false when there is none */
bool smf_mbs_up_inactivity_timer(uint32_t *seconds);

/* Whether the MB-SMF provisions the User Plane Inactivity Timer for this session now: the operator configured one and the
 * session is a multicast MBS session that forwards (an inactive one has nothing to be inactive about; the timer comes
 * with its activation). *seconds (if not NULL) is the timer. */
bool smf_mbs_sess_up_inactivity_wanted(const smf_mbs_sess_t *mbs_sess, uint32_t *seconds);

/* The Apply Action of the FARs of a multicast MBS session that does not forward (smf_mbs_sess_forwarding_stopped()):
 * "BUFF" and "NOCP" when the MB-UPF deactivated it and its DL data report is to activate it again, "DROP" when the AF
 * deactivated it. */
uint16_t smf_mbs_sess_stopped_apply_action(const smf_mbs_sess_t *mbs_sess);

/* Whether the session uses multicast transport over N6mb (the MB-UPF joins the multicast tree of the AF or MBSTF at the establishment of
 * the session, the JMBSSM flag): no ingress tunnel address was asked for and the session has an SSM. */
bool smf_mbs_sess_multicast_ingress(const smf_mbs_sess_t *mbs_sess);

/* The SMFs that are subscribed to the context of the multicast MBS session changed: \p none says that no SMF is subscribed. When the last
 * one is gone the MB-UPF is told to stop forwarding the session data (the Apply Action of the FARs is DROP), when one subscribes again to
 * forward (a session that is inactive stays so). Only a session with multicast transport over N6mb is concerned.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.2.2. */
void smf_mbs_sess_subscribers_changed(smf_mbs_sess_t *mbs_sess, bool none);

/* What the change of the activity status of a multicast MBS session asks of the MB-SMF (TS 23.247 V19.3.0 clauses 7.2.5.2
 * and 7.2.5.3). The AF's Update and the reports of the MB-UPF fill it alike. */
typedef struct smf_mbs_activity_change_s {
    bool activated;             /* the session became active: the NG-RAN nodes, the subscribers, the PDU sessions are told */
    bool deactivated;           /* the session became inactive: the same */
    bool stop_forwarding;       /* the MB-UPF is told to stop forwarding (clause 7.2.5.3 step 2) */
    bool resume_forwarding;     /* the MB-UPF is told to forward again, with the timer (clause 7.2.5.2 step 15) */
    bool n2_deactivation;       /* only the AMFs are sent the deactivation: the release of an active session (clause 7.2.2.3) */
} smf_mbs_activity_change_t;

/* Tells the MB-UPF, the AMFs, the subscribers of the multicast context and the PDU sessions that receive the session
 * individually of the change, in the order that the AF's request always had (the steps of TS 23.247 V19.3.0 clauses
 * 7.2.5.2 and 7.2.5.3). */
void smf_mbs_sess_activity_changed(smf_mbs_sess_t *mbs_sess, const smf_mbs_activity_change_t *change);

/* The AF wrote the activity status of the multicast MBS session (the session holds it already): what it asks overrides the
 * activation by the DL data report that a deactivation by the MB-UPF left in place. Returns true when the AF deactivates a
 * session that the MB-UPF deactivated: its FARs, which buffer with NOCP, are to drop ("DROP" or "BUFF" ... if the
 * deactivation is requested by the AF). */
bool smf_mbs_sess_af_wrote_activity_status(smf_mbs_sess_t *mbs_sess);

/* The MB-UPF reports the receipt of DL data of a multicast MBS session that it deactivated (a Downlink Data Report of
 * the Session Report Request): when the session is inactive and the MB-UPF is to activate it (it was deactivated on the
 * user plane inactivity report), it becomes active and the procedure runs. Returns true when it was activated; the
 * report of another session is logged and ignored. */
bool smf_mbs_sess_dl_data_reported(smf_mbs_sess_t *mbs_sess, uint16_t pdr_id);

/* The MB-UPF reports user plane inactivity (a User Plane Inactivity Report): an active multicast MBS session becomes
 * inactive and the procedure runs, with the FARs buffering with NOCP so that the next DL data is reported. Returns true
 * when it was deactivated; the report for a session that is not an active multicast session is logged and ignored. */
bool smf_mbs_sess_up_inactivity_reported(smf_mbs_sess_t *mbs_sess);

/* The release of an MBS session: for a multicast MBS session that is active, "to release radio resources as early as possible, the
 * MB-SMF may trigger Multicast Session Deactivation towards the NG-RAN as specified in steps 5-9 of clause 7.2.5.3, prior to or in
 * parallel with triggering MBS Session Release to the SMF" (TS 23.247 V19.3.0 clause 7.2.2.3): the AMFs of the NG-RAN nodes that have a
 * shared tunnel are sent the deactivation. Returns true when the session is one that this applies to (an inactive one has no radio
 * resources to release, and a broadcast one has no activity status). */
bool smf_mbs_sess_deactivation_at_release(smf_mbs_sess_t *mbs_sess);

/* The function that carries out the change (smf_mbs_sess_activity_changed() by default); NULL puts the default back.
 * For the tests. */
typedef void (*smf_mbs_activity_effects_f)(smf_mbs_sess_t *mbs_sess, const smf_mbs_activity_change_t *change);
void smf_mbs_activity_set_effects(smf_mbs_activity_effects_f effects);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_ACTIVITY_H */
