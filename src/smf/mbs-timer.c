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

#include <ctype.h>
#include <limits.h>

#include "mbs-timer.h"
#include "mbs-nas.h"
#include "mbs-ctxcons.h"
#include "ogs-nas-common.h"

/* the two digits of \p value, the first digit in the low half of the octet (semi-octet representation) */
static uint8_t semi_octet(int value)
{
    return (uint8_t)(((value % 10) << 4) | ((value / 10) % 10));
}

bool smf_mbs_timer_start_time_encode(const char *date_time, uint8_t octets[SMF_MBS_TIMER_START_TIME_LEN])
{
    ogs_time_t time;
    struct tm tm;

    ogs_assert(octets);

    /* the library parser also takes a date alone; an RFC 3339 date-time has a time part, after a "T" */
    if (!date_time || !strchr(date_time, 'T') || !ogs_sbi_time_from_string(&time, (char *)date_time))
        return false;

    ogs_gmtime(ogs_time_sec(time), &tm);
    /* the year is the two last digits of 20yy, as the Year of the time stamp that the Time Zone and Time information element
     * takes over; a later year has no coding */
    if (tm.tm_year < 100 || tm.tm_year > 199)
        return false;

    /* The time part of the information element is universal time.
     * Basis: 3GPP TS 24.008 V19.5.0, clause 10.5.3.9, and 3GPP TS 23.040 V19.0.0, clause 9.2.3.11. */
    octets[0] = semi_octet(tm.tm_year - 100);
    octets[1] = semi_octet(tm.tm_mon + 1);
    octets[2] = semi_octet(tm.tm_mday);
    octets[3] = semi_octet(tm.tm_hour);
    octets[4] = semi_octet(tm.tm_min);
    octets[5] = semi_octet(tm.tm_sec);
    return true;
}

static struct {
    bool configured;
    ogs_time_t limit;       /* a join earlier than this before the start time is rejected */
    bool has_back_off;
    uint8_t back_off;       /* the GPRS timer 3 octet */
} early_join;

/* the whole number of seconds that \p text is, 0 to \p max */
static bool seconds_parse(const char *text, long max, long *seconds)
{
    char *end = NULL;

    if (!text || !*text || !isdigit((unsigned char)*text))
        return false;
    *seconds = strtol(text, &end, 10);
    return !*end && *seconds >= 0 && *seconds <= max;
}

bool smf_mbs_timer_early_join_configure(const char *reject_earlier_than, const char *back_off)
{
    long limit = 0, timer = 0;
    ogs_nas_gprs_timer_t coded;

    memset(&early_join, 0, sizeof(early_join));
    if (!seconds_parse(reject_earlier_than, INT_MAX, &limit))
        return false;
    if (back_off) {
        /* the timer is the GPRS timer 3 of the octet 3 of the MBS back-off timer. Basis: 3GPP TS 24.501 V19.9.0, clause 9.11.4.31. */
        if (!seconds_parse(back_off, INT_MAX, &timer) || timer == 0 || ogs_nas_gprs_timer_3_from_sec(&coded, timer) != OGS_OK)
            return false;
        /* The multiples of 320 hours are not for this timer: TS 24.008 V19.5.0 clause 10.5.7.4, NOTE 1:
         *
         * This timer value unit is only applicable to the T3312 extended value IE, the T3412 extended value IE (see 3GPP TS 24.301 [120]) and the T3512 value IE (see 3GPP TS 24.501 [167]).
         *
         * The longest timer is 31 times 10 hours. */
        if (coded.unit == OGS_NAS_GPRS_TIMER_3_UNIT_MULTIPLES_OF_320_HH)
            return false;
        memcpy(&early_join.back_off, &coded, sizeof(early_join.back_off));
        early_join.has_back_off = true;
    }
    early_join.limit = ogs_time_from_sec(limit);
    early_join.configured = true;
    return true;
}

void smf_mbs_timer_early_join_reset(void)
{
    memset(&early_join, 0, sizeof(early_join));
}

bool smf_mbs_timer_early_join_rejected(const char *start_time, bool *has_back_off, uint8_t *back_off)
{
    ogs_time_t start;

    ogs_assert(has_back_off);
    ogs_assert(back_off);

    if (!early_join.configured || !start_time || !ogs_sbi_time_from_string(&start, (char *)start_time))
        return false;
    if (start <= ogs_time_now() || start - ogs_time_now() <= early_join.limit)
        return false;
    *has_back_off = early_join.has_back_off;
    *back_off = early_join.back_off;
    return true;
}

void smf_mbs_timer_attach_start_times(ogs_list_t *list)
{
    smf_mbs_nas_session_info_t *info = NULL;

    ogs_assert(list);

    ogs_list_for_each(list, info) {
        smf_mbs_sess_t *mbs_sess;
        const char *start_time = NULL;
        ogs_time_t start;

        if (!info->recognized || info->operation != SMF_MBS_NAS_OPERATION_JOIN)
            continue;
        /* the start time of the session now, not one an earlier container of the entry carried */
        info->has_start_time = false;
        if (!info->mbs_sess_found || info->rejection_cause)
            continue;
        mbs_sess = smf_mbs_sess_find_by_tmgi(&info->tmgi);
        if (mbs_sess) {
            start_time = mbs_sess->start_time;
        } else {
            /* the session of another MB-SMF: the start time is the one it reported to the SMF */
            smf_mbs_ctx_cons_t *cons = smf_mbs_ctx_cons_find_by_tmgi(&info->tmgi);

            start_time = smf_mbs_ctx_cons_is_ready(cons) ? cons->start_time : NULL;
        }
        if (!start_time || !ogs_sbi_time_from_string(&start, (char *)start_time))
            continue;
        /* A UE that joins before the session starts is accepted and told when it starts; the SMF may also refuse it, which this
         * SMF does not do.
         * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.1.3, and 3GPP TS 24.501 V19.9.0, clauses 6.3.2.2 and 6.4.1.3. */
        if (start > ogs_time_now() &&
                smf_mbs_timer_start_time_encode(start_time, info->start_time))
            info->has_start_time = true;
    }
}

void smf_mbs_timer_init(void)
{
    smf_mbs_nas_set_container_hook(smf_mbs_timer_attach_start_times);
}
