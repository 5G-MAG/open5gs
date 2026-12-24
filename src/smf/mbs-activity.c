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

#include "context.h"
#include "sbi-path.h"
#include "namf-build.h"
#include "namf-handler.h"
#include "pfcp-path.h"
#include "mbs-n3mb.h"
#include "mbs-ctxsubsc.h"
#include "mbs-indiv.h"
#include "mbs-activity.h"

static bool timer_on;
static uint32_t timer_seconds;

bool smf_mbs_up_inactivity_configure(const char *seconds)
{
    char *end = NULL;
    unsigned long long value;

    if (!seconds) {
        timer_on = false;
        timer_seconds = 0;
        return true;
    }
    if (!*seconds || *seconds == '-')
        return false;
    value = strtoull(seconds, &end, 10);
    if (*end || value == 0 || value > UINT32_MAX)
        return false;

    timer_on = true;
    timer_seconds = (uint32_t)value;
    return true;
}

bool smf_mbs_up_inactivity_timer(uint32_t *seconds)
{
    if (!timer_on)
        return false;
    if (seconds)
        *seconds = timer_seconds;
    return true;
}

static bool is_multicast(const smf_mbs_sess_t *mbs_sess)
{
    return mbs_sess->service_type && !strcmp(mbs_sess->service_type, "MULTICAST");
}

bool smf_mbs_sess_up_inactivity_wanted(const smf_mbs_sess_t *mbs_sess, uint32_t *seconds)
{
    ogs_assert(mbs_sess);

    if (!timer_on || !is_multicast(mbs_sess) || smf_mbs_sess_forwarding_stopped(mbs_sess))
        return false;
    if (seconds)
        *seconds = timer_seconds;
    return true;
}

uint16_t smf_mbs_sess_stopped_apply_action(const smf_mbs_sess_t *mbs_sess)
{
    ogs_assert(mbs_sess);

    return mbs_sess->dl_data_activation ?
            (OGS_PFCP_APPLY_ACTION_BUFF | OGS_PFCP_APPLY_ACTION_NOCP) : OGS_PFCP_APPLY_ACTION_DROP;
}

/* The MB-UPF is told to forward again, and to report the user plane inactivity from now on */
static void send_resume_forwarding(smf_mbs_sess_t *mbs_sess)
{
    smf_n4mb_modification_t mod;

    memset(&mod, 0, sizeof(mod));
    mod.update_apply_action = true;
    mod.provision_inactivity_timer = true;
    if (smf_5gc_pfcp_n4mb_send_session_modification_request(mbs_sess, &mod) != OGS_OK)
        ogs_error("The MB-UPF could not be told to forward mbsSessionRef[%s] again", mbs_sess->mbs_session_ref);
}

void smf_mbs_sess_activity_changed(smf_mbs_sess_t *mbs_sess, const smf_mbs_activity_change_t *change)
{
    ogs_assert(mbs_sess);
    ogs_assert(change);

    /* TS 23.247 V19.3.0 clause 7.2.5.3 step 2: "the MB-SMF still instructs the MB-UPF to stop forwarding and
     * possibly to buffer MBS data." */
    if (change->stop_forwarding)
        smf_mbs_sess_send_apply_action(mbs_sess);

    /* TS 23.247 V19.3.0 clause 7.2.5.2 step 11: "If the MB-SMF finds out there are shared tunnel established, step11-15
     * are performed. The MB-SMF invokes Namf_MBSCommunication_N2MessageTransfer Request (TMGI, N2 SM Information
     * (Activation, TMGI)) to the AMF for those NG-RAN nodes, which have shared tunnel with MB-UPF." Steps 12 to 14 are
     * the AMF's. */
    if (change->activated)
        smf_sbi_send_mbs_multicast_n2_message_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_ACT_REQ, false, NULL);
    /* clause 7.2.5.3 step 5: "If the MB-SMF finds out there are shared tunnel established over N3mb interface, the
     * MB-SMF sends Namf_MBSCommunication_N2MessageTransfer Request (TMGI, N2 SM information (Deactivation, TMGI)) to the
     * AMFs." Steps 3 and 4, the notification of the SMFs for 5GC individual MBS traffic delivery, are the SMF's own
     * work here (smf_mbs_indiv_session_changed()). */
    if (change->deactivated || change->n2_deactivation)
        smf_sbi_send_mbs_multicast_n2_message_transfer(mbs_sess, OpenAPI_mbs_ngap_ie_type_MBS_SES_DEACT_REQ, false, NULL);
    /* clause 7.2.5.2 step 15: "The MB-SMF sends N4mb Session Modification Request to the MB-UPF to forward the
     * received MBS packets." Sent without waiting for the AMFs (NOTE 6 leaves it to the implementation): at the
     * deactivation the NG-RAN node keeps the context and the N3mb shared tunnel (clause 7.2.5.3 step 7). */
    if (change->resume_forwarding)
        send_resume_forwarding(mbs_sess);

    /* The subscribers to the multicast context are told of the activation or deactivation (STATUS_INFO).
     * Basis: 3GPP TS 29.532 V19.3.0, clause 5.3.2.11.1. */
    if (change->activated || change->deactivated)
        smf_mbs_ctx_report_event(mbs_sess, OpenAPI_context_status_event_type_STATUS_INFO, NULL);

    /* The PDU sessions that receive the session individually: the DL PDRs go with the deactivation and come back with the
     * activation. Basis: 3GPP TS 29.244 V19.6.0, clause 5.34.3.2. */
    if (change->activated || change->deactivated)
        smf_mbs_indiv_session_changed(mbs_sess);

    /* TS 23.247 V19.3.0 clause 7.2.5.2 steps 3 and 8b, issued after the AF has been answered (when the AF asked) so that a slow or
     * unreachable AMF cannot delay the Update response */
    if (change->activated)
        smf_mbs_activate_joined_ues(mbs_sess);
}

bool smf_mbs_sess_af_wrote_activity_status(smf_mbs_sess_t *mbs_sess)
{
    bool overrides;

    ogs_assert(mbs_sess);

    overrides = mbs_sess->dl_data_activation &&
            mbs_sess->activity_status == OpenAPI_mbs_session_activity_status_INACTIVE;
    mbs_sess->dl_data_activation = false;
    return overrides;
}

static smf_mbs_activity_effects_f effects = smf_mbs_sess_activity_changed;

void smf_mbs_activity_set_effects(smf_mbs_activity_effects_f f)
{
    effects = f ? f : smf_mbs_sess_activity_changed;
}

bool smf_mbs_sess_dl_data_reported(smf_mbs_sess_t *mbs_sess, uint16_t pdr_id)
{
    smf_mbs_activity_change_t change;

    ogs_assert(mbs_sess);

    /* TS 23.247 V19.3.0 clause 7.2.5.2 step 1: "When the MB-UPF receives downlink data for a multicast MBS session, based
     * on the instruction from the MB-SMF (as described in clause 7.2.5.3), the MB-UPF sends N4mb Notification (N4 Session
     * ID) to the MB-SMF for indicating the arrival of DL MBS data." The instruction is the BUFF and NOCP Apply Action of
     * the session that the MB-UPF deactivated; a session that the AF deactivated drops, and waits for the AF. */
    if (!is_multicast(mbs_sess) || !smf_mbs_sess_forwarding_stopped(mbs_sess) || !mbs_sess->dl_data_activation ||
            mbs_sess->release_triggered) {
        ogs_warn("MBS Session mbsSessionRef[%s]: downlink data arrived for PDR [%u] at the MB-UPF; no action (a %s "
                "session that is %s is not activated by a DL data report)", mbs_sess->mbs_session_ref, pdr_id,
                mbs_sess->service_type ? mbs_sess->service_type : "(unknown)",
                !is_multicast(mbs_sess) ? "not multicast" : !smf_mbs_sess_forwarding_stopped(mbs_sess) ? "active" :
                mbs_sess->release_triggered ? "being released" : "deactivated by the AF");
        return false;
    }

    ogs_info("MBS Session mbsSessionRef[%s]: downlink data arrived for PDR [%u] at the MB-UPF; the multicast MBS "
            "session is activated", mbs_sess->mbs_session_ref, pdr_id);
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_ACTIVE;
    mbs_sess->dl_data_activation = false;

    memset(&change, 0, sizeof(change));
    change.activated = true;
    change.resume_forwarding = true;
    effects(mbs_sess, &change);
    return true;
}

bool smf_mbs_sess_up_inactivity_reported(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_activity_change_t change;

    ogs_assert(mbs_sess);

    if (!is_multicast(mbs_sess) || smf_mbs_sess_forwarding_stopped(mbs_sess) || mbs_sess->release_triggered) {
        ogs_warn("MBS Session mbsSessionRef[%s]: the MB-UPF reports user plane inactivity; no action (a %s session "
                "that is %s is not deactivated by it)", mbs_sess->mbs_session_ref,
                mbs_sess->service_type ? mbs_sess->service_type : "(unknown)",
                !is_multicast(mbs_sess) ? "not multicast" : smf_mbs_sess_forwarding_stopped(mbs_sess) ? "inactive" :
                "being released");
        return false;
    }

    ogs_info("MBS Session mbsSessionRef[%s]: the MB-UPF reports user plane inactivity; the multicast MBS session is "
            "deactivated", mbs_sess->mbs_session_ref);
    mbs_sess->activity_status = OpenAPI_mbs_session_activity_status_INACTIVE;
    mbs_sess->dl_data_activation = true;

    memset(&change, 0, sizeof(change));
    change.deactivated = true;
    change.stop_forwarding = true;
    effects(mbs_sess, &change);
    return true;
}

bool smf_mbs_sess_deactivation_at_release(smf_mbs_sess_t *mbs_sess)
{
    smf_mbs_activity_change_t change;

    ogs_assert(mbs_sess);

    if (!is_multicast(mbs_sess) || smf_mbs_sess_forwarding_stopped(mbs_sess))
        return false;

    /* TS 23.247 V19.3.0 clause 7.2.5.3 step 5: the AMFs are sent the deactivation (smf_mbs_sess_activity_changed()). The
     * session is released: it has no status to change, and the subscribers and the PDU sessions are told of the release. */
    memset(&change, 0, sizeof(change));
    change.n2_deactivation = true;
    effects(mbs_sess, &change);
    return true;
}
