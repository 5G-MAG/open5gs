/*
 * The recurring time periods of the MBSR Operation allowed information (type RecurTime of the Access and Mobility
 * Subscription data).
 */

#include "mbsr-recur.h"

#define DAY 86400LL
#define MAX_OCCURRENCE_DAYS 400

/* A DateTime read with its own offset: the seconds since the epoch, the local date and the local time of day */
typedef struct recur_time_s {
    int64_t utc;
    int64_t offset;     /* seconds east of UTC */
    int64_t day;        /* the local day, as the days since the epoch */
    int64_t time_of_day;
    int year, month, mday;
} recur_time_t;

static int64_t floor_div(int64_t a, int64_t b)
{
    int64_t q = a / b;

    return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

/* The days since 1970-01-01 of a civil date, and its inverse (proleptic Gregorian calendar) */
static int64_t days_from_civil(int64_t y, int m, int d)
{
    int64_t era, yoe, doy, doe;

    y -= m <= 2;
    era = floor_div(y, 400);
    yoe = y - era * 400;
    doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void civil_from_days(int64_t z, int *year, int *month, int *mday)
{
    int64_t era, doe, yoe, y, doy, mp;

    z += 719468;
    era = floor_div(z, 146097);
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    *mday = (int)(doy - (153 * mp + 2) / 5 + 1);
    *month = (int)(mp < 10 ? mp + 3 : mp - 9);
    *year = (int)(y + (*month <= 2));
}

/* 1 for Monday to 7 for Sunday (1970-01-01 was a Thursday) */
static int weekday_of(int64_t day)
{
    return (int)(((day % 7) + 7 + 3) % 7) + 1;
}

/* The date part of a DateTime: false when it is not a date */
static bool date_of(const char *s, int *year, int *month, int *mday)
{
    int n = 0;

    if (!s || sscanf(s, "%4d-%2d-%2d%n", year, month, mday, &n) != 3 || n != 10)
        return false;
    return *month >= 1 && *month <= 12 && *mday >= 1 && *mday <= 31;
}

/* A DateTime (RFC 3339): false when it is not one */
static bool time_of(const char *s, recur_time_t *t)
{
    int hour, minute, second, n = 0, oh, om;
    const char *p;
    int64_t local;

    memset(t, 0, sizeof(*t));
    if (!s || !date_of(s, &t->year, &t->month, &t->mday) || s[10] != 'T')
        return false;
    if (sscanf(s + 11, "%2d:%2d:%2d%n", &hour, &minute, &second, &n) != 3 || n != 8)
        return false;
    if (hour > 23 || minute > 59 || second > 60)
        return false;
    p = s + 11 + n;
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9')
            p++;
    }
    if (*p == 'Z' || *p == 'z') {
        t->offset = 0;
    } else if ((*p == '+' || *p == '-') && sscanf(p + 1, "%2d:%2d", &oh, &om) == 2 && oh <= 23 && om <= 59) {
        t->offset = (oh * 3600 + om * 60) * (*p == '-' ? -1 : 1);
    } else
        return false;

    t->day = days_from_civil(t->year, t->month, t->mday);
    t->time_of_day = hour * 3600 + minute * 60 + second;
    local = t->day * DAY + t->time_of_day;
    t->utc = local - t->offset;
    return true;
}

static bool listed(const OpenAPI_list_t *list, int value)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(list, node) {
        if (node->data && (int)*(double *)node->data == value)
            return true;
    }
    return false;
}

/* Whether the day of a date of the list is \p mday, and the month of it is \p month when the month is given */
static bool date_listed(const OpenAPI_list_t *list, int mday, int month)
{
    OpenAPI_lnode_t *node = NULL;

    OpenAPI_list_for_each(list, node) {
        int y, m, d;

        if (date_of(node->data, &y, &m, &d) && d == mday && (month == 0 || m == month))
            return true;
    }
    return false;
}

/* Whether an occurrence starts on the local day \p day, whose first occurrence started on the day of \p anchor */
static bool day_selected(const OpenAPI_recur_time_t *recur, const recur_time_t *anchor, int64_t day)
{
    int year, month, mday, wday = weekday_of(day), week;

    civil_from_days(day, &year, &month, &mday);
    week = (mday - 1) / 7 + 1;

    switch (recur->recur_type) {
    case OpenAPI_recur_type_DAILY:
        return true;
    case OpenAPI_recur_type_WEEKDAYS_ONLY:
        return wday <= 5;
    case OpenAPI_recur_type_WEEKENDS_ONLY:
        return wday >= 6;
    case OpenAPI_recur_type_WEEKLY:
        if (recur->recur_day)
            return listed(recur->recur_day, wday);
        return anchor && weekday_of(anchor->day) == wday;
    case OpenAPI_recur_type_MONTHLY_BY_DATE:
        if (recur->recur_date)
            return date_listed(recur->recur_date, mday, 0);
        return anchor && anchor->mday == mday;
    case OpenAPI_recur_type_MONTHLY_BY_DAY:
        if (recur->recur_day ? !listed(recur->recur_day, wday) : !(anchor && weekday_of(anchor->day) == wday))
            return false;
        if (recur->recur_week)
            return listed(recur->recur_week, week);
        return anchor && (anchor->mday - 1) / 7 + 1 == week;
    case OpenAPI_recur_type_YEARLY:
        /* the months of recurMonth and the days of the dates; the dates give the month when recurMonth is absent */
        if (recur->recur_month) {
            if (!listed(recur->recur_month, month))
                return false;
            if (recur->recur_date)
                return date_listed(recur->recur_date, mday, 0);
            return anchor && anchor->mday == mday;
        }
        if (recur->recur_date)
            return date_listed(recur->recur_date, mday, month);
        return anchor && anchor->month == month && anchor->mday == mday;
    default:
        return false;
    }
}

/* The window is the first occurrence and recurType with its lists selects the days that repeat its time of day and length.
 * Basis: 3GPP TS 29.503 V19.7.0, clause 6.1.6.2.111. */
bool amf_mbsr_recur_time_holds(const OpenAPI_recur_time_t *recur, ogs_time_t now)
{
    recur_time_t start = { 0 }, end = { 0 }, last = { 0 };
    bool has_start = false, has_end = false;
    int64_t now_s, offset = 0, local_now, first_tod = 0, length, day_now, k, days;
    const OpenAPI_valid_time_period_t *window;

    if (!recur)
        return false;
    now_s = ogs_time_sec(now);

    window = recur->recur_time_window;
    if (window) {
        has_start = window->start_time && time_of(window->start_time, &start);
        has_end = window->end_time && time_of(window->end_time, &end);
        /* a time that is not a DateTime is not one that holds */
        if ((window->start_time && !has_start) || (window->end_time && !has_end))
            return false;
    }

    if (recur->recur_end_time) {
        if (!time_of(recur->recur_end_time, &last) || now_s > last.utc)
            return false;
    }

    /* once: the window */
    if (recur->recur_type == OpenAPI_recur_type_NULL) {
        if (!has_start && !has_end)
            return false;
        return (!has_start || now_s >= start.utc) && (!has_end || now_s <= end.utc);
    }

    offset = has_start ? start.offset : (has_end ? end.offset : 0);
    if (has_start)
        first_tod = start.time_of_day;
    if (has_start && has_end) {
        length = end.utc - start.utc;
        if (length < 0)
            return false;
    } else if (has_start) {
        length = DAY - 1 - start.time_of_day;
    } else if (has_end) {
        length = end.time_of_day;
    } else {
        length = DAY - 1;
    }

    local_now = now_s + offset;
    day_now = floor_div(local_now, DAY);
    days = (first_tod + length) / DAY + 1;
    if (days > MAX_OCCURRENCE_DAYS)
        return false;

    /* an occurrence that started on one of the days before may still last */
    for (k = 0; k < days; k++) {
        int64_t day = day_now - k, from = day * DAY + first_tod;

        if (has_start && day < start.day)
            break;
        if (local_now < from || local_now > from + length)
            continue;
        if (day_selected(recur, has_start ? &start : NULL, day))
            return true;
    }
    return false;
}
