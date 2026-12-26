/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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


#include "mbsr.h"

/* === Subscription === */

#define SECONDS_OF_DAY 86400
#define MAX_DAYS_OF_RECURRENCE 366

static bool allowed_in(const OpenAPI_mbsr_location_info_t *location, const ogs_5gs_tai_t *tai);
static bool allowed_at(const OpenAPI_mbsr_time_info_t *time_info, ogs_time_t now, ogs_time_t *change);
static bool in_window(const OpenAPI_valid_time_period_t *window, ogs_time_t now, ogs_time_t *change);
static bool in_recurrence(const OpenAPI_recur_time_t *recurrence, ogs_time_t now, ogs_time_t *change);
static bool recurs_on(const OpenAPI_recur_time_t *recurrence, int64_t day, int64_t first_day);
static bool has_number(const OpenAPI_list_t *numbers, int number);
static bool has_date(const OpenAPI_list_t *dates, int month, int day);
static void changes_at(ogs_time_t *change, ogs_time_t at);
static int utc_offset(const char *date_time);

bool amf_mbsr_allowed(const OpenAPI_mbsr_operation_allowed_t *subscription,
        const ogs_5gs_tai_t *tai, ogs_time_t now, ogs_time_t *change)
{
    ogs_time_t at = 0;
    bool allowed;

    ogs_assert(tai);

    allowed = subscription && subscription->is_mbsr_operation_allowed_ind && subscription->mbsr_operation_allowed_ind &&
        allowed_in(subscription->mbsr_location_info, tai) &&
        allowed_at(subscription->mbsr_time_info, now, &at);
    if (change)
        *change = at;
    return allowed;
}

static bool allowed_in(const OpenAPI_mbsr_location_info_t *location, const ogs_5gs_tai_t *tai)
{
    OpenAPI_lnode_t *node = NULL;

    if (!location)
        return true;

    OpenAPI_list_for_each(location->mbsr_location, node) {
        OpenAPI_tai_t *allowed = node->data;
        ogs_plmn_id_t plmn_id;

        if (!allowed || !allowed->tac || !allowed->plmn_id || !allowed->plmn_id->mcc || !allowed->plmn_id->mnc)
            continue;
        if (ogs_sbi_parse_plmn_id(&plmn_id, allowed->plmn_id) &&
                memcmp(&plmn_id, &tai->plmn_id, OGS_PLMN_ID_LEN) == 0 &&
                ogs_uint24_from_string_hexadecimal(allowed->tac).v == tai->tac.v)
            return true;
    }

    /* [Not implemented] Jaime (UPV): the Area Codes (mbsrLocationAreas), "Area Codes that can be interpreted by AMF
     * into TAIs" (TS 29.503 V19.7.0 clause 6.1.6.2.109). The AMF has no table of the operator with them, and does not
     * authorize an MBSR in an area that it does not know. */
    if (location->mbsr_location_areas)
        ogs_warn("MBSR operation restricted to Area Codes, which are not known");
    return false;
}

/* [Implementation-defined] Jaime (UPV): one of the time windows or one of the recurring periods is enough. */
static bool allowed_at(const OpenAPI_mbsr_time_info_t *time_info, ogs_time_t now, ogs_time_t *change)
{
    OpenAPI_lnode_t *node = NULL;
    bool restricted = false, allowed = false;

    if (!time_info)
        return true;

    OpenAPI_list_for_each(time_info->mbsr_time_window, node) {
        restricted = true;
        if (node->data && in_window(node->data, now, change))
            allowed = true;
    }
    OpenAPI_list_for_each(time_info->mbsr_recur_time, node) {
        restricted = true;
        if (node->data && in_recurrence(node->data, now, change))
            allowed = true;
    }
    return allowed || !restricted;
}

static bool in_window(const OpenAPI_valid_time_period_t *window, ogs_time_t now, ogs_time_t *change)
{
    ogs_time_t start = 0, end = 0;

    if ((window->start_time && !ogs_sbi_time_from_string(&start, window->start_time)) ||
        (window->end_time && !ogs_sbi_time_from_string(&end, window->end_time))) {
        ogs_error("Invalid time window of MBSR operation");
        return false;
    }
    if (window->start_time && now < start) {
        changes_at(change, start);
        return false;
    }
    if (window->end_time) {
        if (now >= end)
            return false;
        changes_at(change, end);
    }
    return true;
}

/*
 * [Implementation-defined] Jaime (UPV): the time window is the first occurrence, and it is repeated at the same time of
 * the days of the recurrence. The days are those of the UTC offset of its start; without a window, whole days of UTC.
 */
static bool in_recurrence(const OpenAPI_recur_time_t *recurrence, ogs_time_t now, ogs_time_t *change)
{
    const OpenAPI_valid_time_period_t *window = recurrence->recur_time_window;
    ogs_time_t start = 0, end = ogs_time_from_sec(SECONDS_OF_DAY), last = 0;
    int64_t offset = 0, first_day, day, today;
    bool inside = false;

    if ((window && (!window->start_time || !window->end_time ||
                    !ogs_sbi_time_from_string(&start, window->start_time) ||
                    !ogs_sbi_time_from_string(&end, window->end_time))) ||
        (recurrence->recur_end_time && !ogs_sbi_time_from_string(&last, recurrence->recur_end_time)) ||
        end <= start || end - start > ogs_time_from_sec((ogs_time_t)MAX_DAYS_OF_RECURRENCE * SECONDS_OF_DAY)) {
        ogs_error("Invalid recurring time of MBSR operation");
        return false;
    }

    if (window)
        offset = utc_offset(window->start_time);
    first_day = (ogs_time_sec(start) + offset) / SECONDS_OF_DAY;
    today = (ogs_time_sec(now) + offset) / SECONDS_OF_DAY;
    for (day = today - ogs_time_sec(end - start) / SECONDS_OF_DAY - 1; day <= today + 1; day++) {
        ogs_time_t from = start + ogs_time_from_sec((day - first_day) * SECONDS_OF_DAY);
        ogs_time_t to = from + (end - start);

        if ((window && day < first_day) || !recurs_on(recurrence, day, first_day) ||
                (recurrence->recur_end_time && from >= last))
            continue;
        if (now < from) {
            changes_at(change, from);
        } else if (now < to) {
            changes_at(change, to);
            inside = true;
        }
    }
    /* the first occurrence later than tomorrow is looked for tomorrow */
    changes_at(change, now + ogs_time_from_sec(SECONDS_OF_DAY));
    return inside;
}

/* Whether the recurrence has the \p day, in days since 1970. What it leaves out is as in its first day. */
static bool recurs_on(const OpenAPI_recur_time_t *recurrence, int64_t day, int64_t first_day)
{
    time_t seconds = day * SECONDS_OF_DAY, first_seconds = first_day * SECONDS_OF_DAY;
    struct tm tm, first;
    int weekday;

    gmtime_r(&seconds, &tm);
    gmtime_r(&first_seconds, &first);
    weekday = tm.tm_wday ? tm.tm_wday : 7;      /* DayOfWeek: from 1, Monday, to 7, Sunday */

    switch (recurrence->recur_type) {
    case OpenAPI_recur_type_NULL:
    case OpenAPI_recur_type_DAILY:
        return true;
    case OpenAPI_recur_type_WEEKDAYS_ONLY:
        return weekday <= 5;
    case OpenAPI_recur_type_WEEKENDS_ONLY:
        return weekday > 5;
    case OpenAPI_recur_type_WEEKLY:
        return recurrence->recur_day ? has_number(recurrence->recur_day, weekday) : tm.tm_wday == first.tm_wday;
    case OpenAPI_recur_type_MONTHLY_BY_DATE:
        return recurrence->recur_date ? has_date(recurrence->recur_date, 0, tm.tm_mday) : tm.tm_mday == first.tm_mday;
    case OpenAPI_recur_type_MONTHLY_BY_DAY:
        /* [Implementation-defined] Jaime (UPV): recurWeek is 1 for the first of those days of the week in the month. */
        return (recurrence->recur_day ? has_number(recurrence->recur_day, weekday) : tm.tm_wday == first.tm_wday) &&
            has_number(recurrence->recur_week, (tm.tm_mday - 1) / 7 + 1);
    case OpenAPI_recur_type_YEARLY:
        /* the month of recurMonth or, without it, that of each date */
        if (recurrence->recur_month && !has_number(recurrence->recur_month, tm.tm_mon + 1))
            return false;
        if (recurrence->recur_date)
            return has_date(recurrence->recur_date, recurrence->recur_month ? 0 : tm.tm_mon + 1, tm.tm_mday);
        return tm.tm_mday == first.tm_mday && (recurrence->recur_month || tm.tm_mon == first.tm_mon);
    default:
        return false;
    }
}

static bool has_number(const OpenAPI_list_t *numbers, int number)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(numbers, node)
        if (node->data && (int)*(double *)node->data == number)
            return true;
    return false;
}

/* \p month 0 for a date of any month */
static bool has_date(const OpenAPI_list_t *dates, int month, int day)
{
    OpenAPI_lnode_t *node = NULL;
    int y, m, d;

    OpenAPI_list_for_each(dates, node)
        if (node->data && sscanf(node->data, "%d-%d-%d", &y, &m, &d) == 3 && d == day && (!month || m == month))
            return true;
    return false;
}

static void changes_at(ogs_time_t *change, ogs_time_t at)
{
    if (!*change || at < *change)
        *change = at;
}

/* In seconds, of a DateTime that is valid */
static int utc_offset(const char *date_time)
{
    const char *time = strchr(date_time, 'T');
    const char *sign = time ? strpbrk(time, "+-") : NULL;
    int hours = 0, minutes = 0;

    if (!sign || sscanf(sign + 1, "%2d:%2d", &hours, &minutes) < 1)
        return 0;
    return (*sign == '-' ? -1 : 1) * (hours * 3600 + minutes * 60);
}

/* === Registration === */

void amf_mbsr_registering(amf_ue_t *amf_ue, bool mobile_iab)
{
    ogs_assert(amf_ue);

    amf_ue->mbsr.registered = mobile_iab && amf_self()->mbsr.supported;
}

bool amf_mbsr_registration_refused(amf_ue_t *amf_ue)
{
    ogs_assert(amf_ue);

    return amf_ue->mbsr.registered && amf_self()->mbsr.reject_unauthorized &&
        !amf_mbsr_allowed(amf_ue->mbsr.subscription, &amf_ue->nr_tai, ogs_time_now(), NULL);
}

void amf_mbsr_authorize(amf_ue_t *amf_ue)
{
    ogs_assert(amf_ue);

    if (!amf_ue->mbsr.registered)
        return;
    amf_ue->mbsr.authorized = amf_mbsr_allowed(amf_ue->mbsr.subscription, &amf_ue->nr_tai, ogs_time_now(), NULL);
    ogs_info("[%s] %s to operate as MBSR", amf_ue->supi, amf_ue->mbsr.authorized ? "Authorized" : "Not authorized");
}

/*
 * TS 23.501 V19.9.0 clause 5.35A.4: "the TAs included in the registration area are authorized for MBSR operation
 * homogenously".
 * [Implementation-defined] Jaime (UPV): that of an MBSR that is not authorized has the TAs where it is not, so that it
 * registers again where it can operate.
 */
int amf_mbsr_registration_area(amf_ue_t *amf_ue, ogs_5gs_tai_t *tai, int num)
{
    const OpenAPI_mbsr_location_info_t *location;
    bool allowed;
    int i, left = 0;

    ogs_assert(amf_ue);
    ogs_assert(tai);

    if (!amf_ue->mbsr.registered)
        return num;
    location = amf_ue->mbsr.subscription ? amf_ue->mbsr.subscription->mbsr_location_info : NULL;
    allowed = allowed_in(location, &amf_ue->nr_tai);
    for (i = 0; i < num; i++)
        if (allowed_in(location, &tai[i]) == allowed)
            tai[left++] = tai[i];
    /* the TAI list of NAS has 16 at most (TS 24.501 V19.8.0 clause 9.11.3.9) */
    if (left > OGS_MAX_NUM_OF_TAI) {
        tai[0] = amf_ue->nr_tai;
        left = 1;
    }
    return left;
}
