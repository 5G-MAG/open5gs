/*
 * SMF Pause of Charging of a PDU session at the SMF that anchors it (TS 23.502 V19.9.0 clause 4.4.4): when the pause starts, the UP
 * function stops the usage measurement of the URRs that are for charging; when the pause stops, it resumes it (TS 29.244 V19.6.0
 * clause 5.30).
 */

#ifndef SMF_CHARGING_PAUSE_H
#define SMF_CHARGING_PAUSE_H

#include "ogs-app.h"

#ifdef __cplusplus
extern "C" {
#endif

struct smf_sess_s;

/*
 * The URRs of the PDU session that are for charging get the ASPOC flag when the UP function has the NSPOC feature, so that the stop of
 * the usage measurement of the pause is for them. Called before the URRs are sent to the UP function.
 */
void smf_charging_pause_mark_urrs(struct smf_sess_s *sess);

/*
 * The trigger of the pause is met (downlink data for a PDU session that has no N3 tunnel) and the operator's policy (smf.pauseOfCharging)
 * is to pause: the UP function is told, once, with the SUMPC flag. Returns true when a request went out.
 */
bool smf_charging_pause_start(struct smf_sess_s *sess);

/* The SMF receives an UpdateSMContext request: a charging that was paused is unpaused, the UP function is told with the RUMUC flag */
bool smf_charging_pause_stop(struct smf_sess_s *sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_CHARGING_PAUSE_H */
