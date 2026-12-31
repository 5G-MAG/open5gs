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

#ifndef SMF_MBS_TIMER_H
#define SMF_MBS_TIMER_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBS start time of the Received MBS information a UE gets when it joins a multicast MBS session before the session starts.
 * It is the startTime the AF gave the session, in UTC, in the coding of the Time Zone and Time information element without the time
 * zone: year, month, day, hour, minute and second, each of two digits in semi-octet representation (the first digit in the low half
 * of the octet).
 */
#define SMF_MBS_TIMER_START_TIME_LEN 6

/* The octets of the date-time \p date_time (RFC 3339, as the date-time of TS 29.571), converted to UTC. Returns false, with
 * \p octets untouched, when \p date_time is no date-time or its year is not in 2000 to 2099. */
bool smf_mbs_timer_start_time_encode(const char *date_time, uint8_t octets[SMF_MBS_TIMER_START_TIME_LEN]);

/*
 * A join of a multicast MBS session that has not started: the SMF accepts it and tells the UE the start time, or rejects it with the
 * cause "multicast MBS session has not started or will not start soon" and, if it wants, an MBS back-off timer value. It accepts, unless
 * the operator configures the limit (smf.mbsJoinBeforeStart.rejectEarlierThan, seconds): a join that comes more than the limit before the
 * start time of the session is rejected (0: every join before the start time). The back-off timer (smf.mbsJoinBeforeStart.backOffTimer,
 * seconds) is optional; both must be coded in a GPRS timer 3 for the timer, in multiples of 2 seconds up to 62, of 30 seconds up to 930
 * seconds, of a minute, 10 minutes, an hour, 10 hours or 320 hours.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3; 3GPP TS 24.501 V19.9.0, clause 6.3.2.2.
 */
bool smf_mbs_timer_early_join_configure(const char *reject_earlier_than, const char *back_off);

/* No limit: every join is accepted (the default) */
void smf_mbs_timer_early_join_reset(void);

/* Whether the join of a session that starts at \p start_time (NULL: no start time known) is rejected as one that comes too early; when it is,
 * \p *has_back_off says whether a back-off timer goes with the rejection and \p *back_off is its octet (the GPRS timer 3 coding). */
bool smf_mbs_timer_early_join_rejected(const char *start_time, bool *has_back_off, uint8_t *back_off);

/* Has the Received MBS containers built from now on tell the start time of a session to the UEs that join it before it starts.
 * Called where the first start time of a session is stored; calling it again does nothing more. */
void smf_mbs_timer_init(void);

/* The hook of smf_mbs_nas_set_container_hook(): the entries of the joins that are accepted of a session that has not started get
 * its start time, and the others none. */
void smf_mbs_timer_attach_start_times(ogs_list_t *list);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_TIMER_H */
