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

#include "mbs-activity.h"
#include "mbs-chf.h"
#include "mbs-individual.h"
#include "mbs-join.h"
#include "mbs-n3mb.h"
#include "mbs-subsc-context.h"
#include "mbs-upf-group.h"
#include "n4mb-build.h"
#include "namf-handler.h"
#include "pfcp-path.h"
#include "sbi-path.h"

/* An MB-UPF is to report (again) the inactivity of the session, if it is configured. TS 29.244 V19.6.0 clause 5.11.2: "After
 * sending the User Plane Inactivity Report, the UP function shall stop monitoring the user plane activity of the PFCP session" */
static void watch_traffic(smf_mbs_upf_t *upf)
{
    smf_mbs_sess_t *mbs_sess = upf->mbs_sess;
    smf_n4mb_modification_t mod;

    memset(&mod, 0, sizeof(mod));
    mod.inactivity_timer = smf_mbs_sess_inactivity_timer(mbs_sess);
    if (mod.inactivity_timer && smf_mbs_upf_is_ready(upf) &&
            smf_5gc_pfcp_n4mb_send_session_modification_request(upf, &mod) != OGS_OK)
        ogs_error("The MB-UPF could not be asked for the inactivity of mbsSessionRef[%s]", mbs_sess->mbs_session_ref);
}

void smf_mbs_sess_set_activity_status(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_session_activity_status_e status,
        bool by_traffic)
{
    OpenAPI_mbs_session_activity_status_e was = OpenAPI_mbs_session_activity_status_NULL;
    smf_mbs_upf_t *upf = NULL;
    bool forwarding_stopped, detected;
    bool activation_started, deactivation_started, stop_forwarding, resume_forwarding;

    ogs_assert(mbs_sess);

    was = mbs_sess->activity_status;
    forwarding_stopped = smf_mbs_sess_forwarding_stopped(mbs_sess);
    detected = mbs_sess->inactive_by_traffic;

    /* TS 32.279 V19.0.0 table 5.2.1.2-1: "MBS Session activity status change to active" and "to inactive" */
    if (status != was)
        smf_mbs_chf_session_event(mbs_sess, status == OpenAPI_mbs_session_activity_status_ACTIVE ?
                SMF_MBS_CHF_TRIGGER_ACTIVITY_ACTIVE : SMF_MBS_CHF_TRIGGER_ACTIVITY_INACTIVE);
    mbs_sess->activity_status = status;
    mbs_sess->inactive_by_traffic = by_traffic && status == OpenAPI_mbs_session_activity_status_INACTIVE;

    /* TS 23.247 V19.3.0 clause 7.2.5.2: “MB-SMF sends Nmbsmf_MBSSession_ContextStatusNotify (MBS Session ID, multicast
     * session state = Active) to SMF(s).” (step 2), and clause 7.2.5.3 step 3 for the deactivation */
    if (status != was)
        smf_mbs_context_report(mbs_sess, SMF_MBS_CONTEXT_EVENT(STATUS_INFO), NULL);

    /* Only the transition into ACTIVE starts the activation procedure, not every PATCH
     * naming activityStatus, as it is the state change.
     * TS 23.247 V19.3.0 clause 7.2.5.1: “The multicast session state transits from Inactive to Active after MBS
     * Session activation procedure”. Acting on an ACTIVE-to-ACTIVE write would page the
     * UEs again for a session that is already active. */
    activation_started = status == OpenAPI_mbs_session_activity_status_ACTIVE &&
        was != OpenAPI_mbs_session_activity_status_ACTIVE;
    /* TS 23.247 V19.3.0 clause 7.2.5.3: “AF sends MBS Deactivation request (TMGI) to the MB-SMF directly” (step 1) */
    deactivation_started = status == OpenAPI_mbs_session_activity_status_INACTIVE &&
        was == OpenAPI_mbs_session_activity_status_ACTIVE;
    stop_forwarding = !forwarding_stopped && smf_mbs_sess_forwarding_stopped(mbs_sess);
    resume_forwarding = forwarding_stopped && !smf_mbs_sess_forwarding_stopped(mbs_sess);

    /* TS 23.247 V19.3.0 clause 7.2.5.3: “the MB-SMF still instructs the MB-UPF to stop forwarding and possibly to
     * buffer MBS data.” (step 2) The AF that deactivates a session which has no traffic ends its activation by traffic.
     * */
    if (stop_forwarding || (detected && !by_traffic && smf_mbs_sess_forwarding_stopped(mbs_sess)))
        smf_mbs_sess_send_apply_actions(mbs_sess);

    /* TS 23.247 V19.3.0 clause 7.2.5.2: “If the MB-SMF finds out there are shared tunnel established, step11-15 are
     * performed. The MB-SMF invokes Namf_MBSCommunication_N2MessageTransfer Request (TMGI, N2 SM Information
     * (Activation, TMGI)) to the AMF for those NG-RAN nodes, which have shared tunnel with MB-UPF.” (step 11) Steps 12
     * to 14 are the AMF's. */
    if (activation_started)
        smf_sbi_send_mbs_multicast_n2_message_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, false, NULL);
    /* clause 7.2.5.3 step 5: "If the MB-SMF finds out there are shared tunnel established over N3mb interface, the
     * MB-SMF sends Namf_MBSCommunication_N2MessageTransfer Request (TMGI, N2 SM information (Deactivation, TMGI)) to the
     * AMFs." */
    if (deactivation_started)
        smf_sbi_send_mbs_multicast_n2_message_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ, false, NULL);
    /* clause 7.2.5.2 step 15: "The MB-SMF sends N4mb Session Modification Request to the MB-UPF to forward the
     * received MBS packets." Sent without waiting for the AMFs (NOTE 6 leaves it to the implementation): at the
     * deactivation the NG-RAN node keeps the context and the N3mb shared tunnel (clause 7.2.5.3 step 7). */
    if (resume_forwarding)
        smf_mbs_sess_send_apply_actions(mbs_sess);
    else if (activation_started)
        ogs_list_for_each(&mbs_sess->upf_list, upf)
            watch_traffic(upf);

    /* TS 23.247 V19.3.0 clause 7.2.5.2 steps 3 and 8b, issued after the AF has been answered so that a slow or
     * unreachable AMF cannot delay this Update response */
    if (activation_started)
        smf_mbs_activate_joined_ues(mbs_sess);
    if (activation_started || deactivation_started)
        smf_mbs_individual_session_changed(mbs_sess);
}

/* === By the SMFs === */

static smf_mbs_sess_t *next_part(smf_mbs_sess_t *mbs_sess, smf_mbs_sess_t *other);
static bool has_smfs(smf_mbs_sess_t *mbs_sess);

void smf_mbs_sess_smfs_changed(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_sess_t *part = NULL;
    bool without_smfs = false;

    ogs_assert(mbs_sess);

    if (mbs_sess->context_copy_id || !mbs_sess->service_type || strcmp(mbs_sess->service_type, "MULTICAST"))
        return;
    without_smfs = !has_smfs(mbs_sess);
    for (part = next_part(mbs_sess, NULL); part; part = next_part(mbs_sess, part)) {
        bool stopped = smf_mbs_sess_forwarding_stopped(part);

        if (part->release_triggered || part->without_smfs == without_smfs || part->ingress_tun_addr_req || !part->ssm)
            continue;
        part->without_smfs = without_smfs;
        ogs_info("MBS Session mbsSessionRef[%s]: %s", part->mbs_session_ref,
                without_smfs ? "no SMF has UEs in it any more" : "an SMF has UEs in it again");
        /* the MB-UPF does not buffer the data of a session without SMFs either */
        if (stopped != smf_mbs_sess_forwarding_stopped(part) || part->inactive_by_traffic)
            smf_mbs_sess_send_apply_actions(part);
    }
}

static bool has_smfs(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_sess_t *part = NULL;

    if (smf_mbs_context_is_subscribed(mbs_sess))
        return true;
    for (part = next_part(mbs_sess, NULL); part; part = next_part(mbs_sess, part))
        if (smf_mbs_sess_num_joined_ues(part))
            return true;
    return false;
}

void smf_mbs_sess_part_added(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_sess_t *part = NULL;

    ogs_assert(mbs_sess);

    for (part = next_part(mbs_sess, NULL); part; part = next_part(mbs_sess, part))
        if (part->without_smfs)
            mbs_sess->without_smfs = true;
}

/* === By the traffic === */

bool smf_mbs_inactivity_time_configure(const char *value)
{
    char *end = NULL;
    unsigned long seconds = 0;

    if (!value || !isdigit((unsigned char)*value))
        return false;
    errno = 0;
    seconds = strtoul(value, &end, 10);
    if (errno || *end || !seconds || seconds > UINT32_MAX)
        return false;
    smf_self()->mbs_inactivity_time = (uint32_t)seconds;
    return true;
}

uint32_t smf_mbs_sess_inactivity_timer(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return mbs_sess->service_type && !strcmp(mbs_sess->service_type, "MULTICAST") &&
        !smf_mbs_sess_forwarding_stopped(mbs_sess) ? smf_self()->mbs_inactivity_time : 0;
}

/* The next session with the same MBS session after \p other, NULL for the first: \p mbs_sess itself, or every part of a location
 * dependent MBS session, whose activity status is one */
static smf_mbs_sess_t *next_part(smf_mbs_sess_t *mbs_sess, smf_mbs_sess_t *other)
{
    if (!mbs_sess->location_dependent)
        return other ? NULL : mbs_sess;
    for (other = other ? ogs_list_next(other) : ogs_list_first(&smf_self()->smf_mbs_sess_list); other;
            other = ogs_list_next(other))
        if (other->tmgi == mbs_sess->tmgi && other->location_dependent && !other->release_triggered)
            return other;
    return NULL;
}

static void set_status_of_all_parts(smf_mbs_sess_t *mbs_sess, OpenAPI_mbs_session_activity_status_e status)
{
    smf_mbs_sess_t *part = NULL;

    for (part = next_part(mbs_sess, NULL); part; part = next_part(mbs_sess, part))
        if (part->activity_status != status)
            smf_mbs_sess_set_activity_status(part, status, true);
}

void smf_mbs_upf_inactivity_reported(smf_mbs_upf_t *upf)
{
    smf_mbs_sess_t *mbs_sess = NULL, *part = NULL;
    ogs_time_t now = ogs_time_now(), last = 0;

    ogs_assert(upf);
    mbs_sess = upf->mbs_sess;

    if (!smf_mbs_sess_inactivity_timer(mbs_sess) || mbs_sess->release_triggered) {
        ogs_info("MBS Session mbsSessionRef[%s]: the MB-UPF reports user plane inactivity, which deactivates nothing",
                mbs_sess->mbs_session_ref);
        return;
    }

    /* [Implementation-defined] Jaime (UPV): an MBS session with several parts (location dependent) or several MB-UPFs is
     * deactivated when the inactivity of each part has been reported by each of its MB-UPFs in the time configured (one second
     * more, for reports that are due together). TS 23.247 V19.3.0 clause 7.2.5.3 speaks of "no data receives for the MBS
     * Session" and does not say how they count. */
    upf->inactivity_reported_at = now;
    last = now - ogs_time_from_sec(smf_self()->mbs_inactivity_time + 1);
    for (part = next_part(mbs_sess, NULL); part; part = next_part(mbs_sess, part)) {
        smf_mbs_upf_t *other = NULL;

        ogs_list_for_each(&part->upf_list, other) {
            if (!other->deleting && other->inactivity_reported_at < last) {
                watch_traffic(upf);
                return;
            }
        }
    }

    ogs_info("MBS Session mbsSessionRef[%s]: no MBS data for %u seconds, the session is deactivated",
            mbs_sess->mbs_session_ref, smf_self()->mbs_inactivity_time);
    set_status_of_all_parts(mbs_sess, OpenAPI_mbs_session_activity_status_INACTIVE);
}

void smf_mbs_sess_data_reported(smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    if (!mbs_sess->inactive_by_traffic || mbs_sess->release_triggered) {
        ogs_info("MBS Session mbsSessionRef[%s]: the MB-UPF reports MBS data, which activates nothing",
                mbs_sess->mbs_session_ref);
        return;
    }
    ogs_info("MBS Session mbsSessionRef[%s]: MBS data arrived, the session is activated", mbs_sess->mbs_session_ref);
    set_status_of_all_parts(mbs_sess, OpenAPI_mbs_session_activity_status_ACTIVE);
}
