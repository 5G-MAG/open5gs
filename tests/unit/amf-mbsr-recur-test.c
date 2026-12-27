/*
 * Unit test of the evaluation of the recurring time periods of the MBSR Operation allowed information (RecurTime of the
 * Access and Mobility Subscription data, src/amf/mbsr-recur.c): whether a time is within one of the occurrences of a
 * period. The time is given, so the test does not depend on the clock.
 *
 * Case of board 84 (card 468): 62a84df6b3d5 (the time information of mbsrOperationAllowed with one or more recurring time
 * periods), which is a "may". The AMF evaluation of the whole mbsrOperationAllowed is in amf-mbsr.
 *
 * Calendar used: 2026-12-01 is a Tuesday, 2026-12-24 a Thursday (the Thursdays of December 2026 are the 3rd, 10th, 17th,
 * 24th and 31st), 2026-12-26 and 2026-12-27 are the weekend.
 *
 * Self-contained (its own main): `meson test amf-mbsr-recur`.
 */

#include <time.h>

#include "ogs-core.h"
#include "ogs-sbi.h"
#include "mbsr-recur.h"

static int checks, failures;

#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { \
        failures++; \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    } \
} while (0)

/* A time "YYYY-MM-DDTHH:MM:SSZ" as the time of the AMF */
static ogs_time_t at(const char *utc)
{
    struct tm tm;

    memset(&tm, 0, sizeof(tm));
    ogs_assert(sscanf(utc, "%4d-%2d-%2dT%2d:%2d:%2dZ", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min,
                &tm.tm_sec) == 6);
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    return ogs_time_from_sec(timegm(&tm));
}

/* Whether \p now is within the RecurTime that is the JSON text \p json */
static bool holds(const char *json, const char *now, int line)
{
    cJSON *item = cJSON_Parse(json);
    OpenAPI_recur_time_t *recur;
    bool result;

    if (!item) {
        failures++;
        fprintf(stderr, "FAIL %s:%d: not JSON: %s\n", __FILE__, line, json);
        return false;
    }
    recur = OpenAPI_recur_time_parseFromJSON(item);
    cJSON_Delete(item);
    if (!recur) {
        failures++;
        fprintf(stderr, "FAIL %s:%d: not a RecurTime: %s\n", __FILE__, line, json);
        return false;
    }
    result = amf_mbsr_recur_time_holds(recur, at(now));
    OpenAPI_recur_time_free(recur);
    return result;
}

#define HOLDS(json, now) CHECK(holds(json, now, __LINE__))
#define NOT_HOLDS(json, now) CHECK(!holds(json, now, __LINE__))

#define WINDOW "\"recurTimeWindow\":{\"startTime\":\"2026-12-01T09:00:00Z\",\"endTime\":\"2026-12-01T11:00:00Z\"}"

/*
 * TS 29.503 V19.7.0 clause 6.1.6.2.111: “When present, this IE indicates the recurrence starting time and ending time.”
 *
 * TS 29.503 V19.7.0 clause 6.1.6.2.111: “When present, this IE indicates the recurrence applicable to a recur time window.”
 *
 * TS 29.503 V19.7.0 clause 6.1.6.2.111: “When present, this IE shall indicate the end time of the recurrence.”
 *
 * The window is the first occurrence; a period of the type DAILY repeats its time of day and its length every day, from the
 * day of its start time to the end time of the recurrence.
 */
static void test_62a84df6b3d5_a_daily_period_repeats_every_day_until_the_end_of_the_recurrence(void)
{
    const char *daily = "{" WINDOW ",\"recurType\":\"DAILY\"}";
    const char *ended = "{" WINDOW ",\"recurType\":\"DAILY\",\"recurEndTime\":\"2026-12-20T00:00:00Z\"}";
    const char *zone = "{\"recurTimeWindow\":{\"startTime\":\"2026-12-01T09:00:00+01:00\","
        "\"endTime\":\"2026-12-01T11:00:00+01:00\"},\"recurType\":\"DAILY\"}";
    const char *night = "{\"recurTimeWindow\":{\"startTime\":\"2026-12-01T22:00:00Z\","
        "\"endTime\":\"2026-12-02T02:00:00Z\"},\"recurType\":\"DAILY\"}";

    /* the first occurrence, and the later days */
    HOLDS(daily, "2026-12-01T10:00:00Z");
    HOLDS(daily, "2026-12-24T10:00:00Z");
    HOLDS(daily, "2026-12-24T09:00:00Z");
    HOLDS(daily, "2026-12-24T11:00:00Z");
    NOT_HOLDS(daily, "2026-12-24T08:59:59Z");
    NOT_HOLDS(daily, "2026-12-24T11:00:01Z");
    /* not before the first occurrence */
    NOT_HOLDS(daily, "2026-11-30T10:00:00Z");
    NOT_HOLDS(daily, "2026-12-01T08:00:00Z");

    /* not after the end of the recurrence */
    HOLDS(ended, "2026-12-19T10:00:00Z");
    NOT_HOLDS(ended, "2026-12-24T10:00:00Z");

    /* the time of day is the one of the time zone that the start time gives */
    HOLDS(zone, "2026-12-24T08:30:00Z");
    NOT_HOLDS(zone, "2026-12-24T10:30:00Z");

    /* an occurrence that goes over midnight: the one that began the day before still lasts */
    HOLDS(night, "2026-12-24T01:00:00Z");
    NOT_HOLDS(night, "2026-12-24T03:00:00Z");
    HOLDS(night, "2026-12-24T23:00:00Z");
    NOT_HOLDS(night, "2026-12-01T01:00:00Z");
}

/*
 * TS 29.503 V19.7.0 clause 6.1.6.2.111: “When present, this IE indicates the day of week in which recurrence occurs.”
 *
 * TS 29.571 V19.8.0 clause 5.2.2: “"1" shall indicate "Monday", and the subsequent weekdays shall be indicated with the next
 * higher numbers.”
 *
 * The days of the week of recurDay for WEEKLY; without them the day of the first occurrence (a Tuesday). WEEKDAYS_ONLY and
 * WEEKENDS_ONLY are the days from Monday to Friday and Saturday and Sunday.
 */
static void test_62a84df6b3d5_a_weekly_period_occurs_on_the_days_of_the_week(void)
{
    const char *monday_thursday = "{" WINDOW ",\"recurType\":\"WEEKLY\",\"recurDay\":[1,4]}";
    const char *first_day = "{" WINDOW ",\"recurType\":\"WEEKLY\"}";
    const char *weekdays = "{" WINDOW ",\"recurType\":\"WEEKDAYS_ONLY\"}";
    const char *weekends = "{" WINDOW ",\"recurType\":\"WEEKENDS_ONLY\"}";

    HOLDS(monday_thursday, "2026-12-24T10:00:00Z");
    HOLDS(monday_thursday, "2026-12-21T10:00:00Z");
    NOT_HOLDS(monday_thursday, "2026-12-25T10:00:00Z");
    NOT_HOLDS(monday_thursday, "2026-12-22T10:00:00Z");
    NOT_HOLDS(monday_thursday, "2026-12-24T12:00:00Z");

    HOLDS(first_day, "2026-12-22T10:00:00Z");
    NOT_HOLDS(first_day, "2026-12-24T10:00:00Z");

    HOLDS(weekdays, "2026-12-24T10:00:00Z");
    HOLDS(weekdays, "2026-12-25T10:00:00Z");
    NOT_HOLDS(weekdays, "2026-12-26T10:00:00Z");
    NOT_HOLDS(weekdays, "2026-12-27T10:00:00Z");

    HOLDS(weekends, "2026-12-26T10:00:00Z");
    HOLDS(weekends, "2026-12-27T10:00:00Z");
    NOT_HOLDS(weekends, "2026-12-24T10:00:00Z");
    NOT_HOLDS(weekends, "2026-12-28T10:00:00Z");
}

/*
 * TS 29.503 V19.7.0 clause 6.1.6.2.111: “When present, this IE indicates the date in which recurrence occurs.”
 *
 * TS 29.503 V19.7.0 clause 6.1.6.2.111: “When present, this IE indicates the number of the week in which recurrence occurs.”
 *
 * TS 29.503 V19.7.0 clause 6.1.6.2.111: “When present, this IE indicates the month in which recurrence occurs.”
 *
 * MONTHLY_BY_DATE: the days of the month of recurDate (the first occurrence's day without it). MONTHLY_BY_DAY: the day of
 * the week of recurDay in the week of recurWeek (the nth such day of the month). YEARLY: the months of recurMonth and the
 * days of recurDate; the dates give their month when recurMonth is absent; without lists the day of the first occurrence.
 */
static void test_62a84df6b3d5_a_monthly_or_yearly_period_occurs_on_the_dates_and_the_weeks(void)
{
    const char *dates = "{" WINDOW ",\"recurType\":\"MONTHLY_BY_DATE\",\"recurDate\":[\"2026-01-05T00:00:00Z\","
        "\"2026-01-24T00:00:00Z\"]}";
    const char *first_date = "{" WINDOW ",\"recurType\":\"MONTHLY_BY_DATE\"}";
    const char *fourth_thursday = "{" WINDOW ",\"recurType\":\"MONTHLY_BY_DAY\",\"recurWeek\":[4],\"recurDay\":[4]}";
    const char *fifth_thursday = "{" WINDOW ",\"recurType\":\"MONTHLY_BY_DAY\",\"recurWeek\":[5],\"recurDay\":[4]}";
    const char *december = "{" WINDOW ",\"recurType\":\"YEARLY\",\"recurMonth\":[12],\"recurDate\":[\"2026-01-24T00:00:00Z\"]}";
    const char *date_in_year = "{" WINDOW ",\"recurType\":\"YEARLY\",\"recurDate\":[\"2025-12-24T00:00:00Z\"]}";
    const char *first_day = "{" WINDOW ",\"recurType\":\"YEARLY\"}";

    HOLDS(dates, "2026-12-24T10:00:00Z");
    HOLDS(dates, "2027-01-05T10:00:00Z");
    NOT_HOLDS(dates, "2026-12-23T10:00:00Z");
    NOT_HOLDS(dates, "2026-12-24T12:00:00Z");
    HOLDS(first_date, "2027-01-01T10:00:00Z");
    NOT_HOLDS(first_date, "2026-12-24T10:00:00Z");

    HOLDS(fourth_thursday, "2026-12-24T10:00:00Z");
    NOT_HOLDS(fourth_thursday, "2026-12-17T10:00:00Z");
    NOT_HOLDS(fourth_thursday, "2026-12-31T10:00:00Z");
    NOT_HOLDS(fourth_thursday, "2026-12-25T10:00:00Z");
    HOLDS(fifth_thursday, "2026-12-31T10:00:00Z");
    NOT_HOLDS(fifth_thursday, "2026-12-24T10:00:00Z");

    HOLDS(december, "2026-12-24T10:00:00Z");
    HOLDS(december, "2027-12-24T10:00:00Z");
    NOT_HOLDS(december, "2026-11-24T10:00:00Z");
    NOT_HOLDS(december, "2026-12-25T10:00:00Z");
    HOLDS(date_in_year, "2026-12-24T10:00:00Z");
    NOT_HOLDS(date_in_year, "2026-11-24T10:00:00Z");
    HOLDS(first_day, "2027-12-01T10:00:00Z");
    NOT_HOLDS(first_day, "2026-12-24T10:00:00Z");
}

/*
 * The window alone is one occurrence; a window that lacks its start or its end begins at the start or ends at the end of the
 * day; a period without window takes whole days; what is not a time, or an end before the start, is not within.
 *
 * TS 29.503 V19.7.0 clause 6.1.6.2.46: “If absent, indicates there is no start time, and it shall be valid immediately.”
 *
 * TS 29.503 V19.7.0 clause 6.1.6.2.46: “If absent, indicates there is no end time.”
 */
static void test_62a84df6b3d5_the_window_that_is_alone_or_open_or_absent_or_not_valid(void)
{
    const char *once = "{" WINDOW "}";
    const char *only_start = "{\"recurTimeWindow\":{\"startTime\":\"2026-12-01T09:00:00Z\"},\"recurType\":\"DAILY\"}";
    const char *only_end = "{\"recurTimeWindow\":{\"endTime\":\"2026-12-01T11:00:00Z\"},\"recurType\":\"DAILY\"}";
    const char *no_window_daily = "{\"recurType\":\"DAILY\"}";
    const char *no_window_thursday = "{\"recurType\":\"WEEKLY\",\"recurDay\":[4]}";
    const char *nothing = "{}";
    const char *bad_start = "{\"recurTimeWindow\":{\"startTime\":\"yesterday\"},\"recurType\":\"DAILY\"}";
    const char *backwards = "{\"recurTimeWindow\":{\"startTime\":\"2026-12-01T11:00:00Z\","
        "\"endTime\":\"2026-12-01T09:00:00Z\"},\"recurType\":\"DAILY\"}";
    const char *bad_end = "{" WINDOW ",\"recurType\":\"DAILY\",\"recurEndTime\":\"never\"}";

    HOLDS(once, "2026-12-01T10:00:00Z");
    NOT_HOLDS(once, "2026-12-02T10:00:00Z");
    NOT_HOLDS(once, "2026-11-30T10:00:00Z");

    NOT_HOLDS(only_start, "2026-12-24T08:00:00Z");
    HOLDS(only_start, "2026-12-24T09:00:00Z");
    HOLDS(only_start, "2026-12-24T23:59:59Z");
    NOT_HOLDS(only_start, "2026-12-25T00:00:00Z");
    HOLDS(only_end, "2026-12-24T00:00:00Z");
    HOLDS(only_end, "2026-12-24T11:00:00Z");
    NOT_HOLDS(only_end, "2026-12-24T12:00:00Z");

    HOLDS(no_window_daily, "2026-12-24T00:00:00Z");
    HOLDS(no_window_daily, "2026-12-24T23:59:59Z");
    HOLDS(no_window_thursday, "2026-12-24T12:00:00Z");
    NOT_HOLDS(no_window_thursday, "2026-12-25T00:00:00Z");
    NOT_HOLDS(no_window_thursday, "2026-12-23T23:59:59Z");

    NOT_HOLDS(nothing, "2026-12-24T10:00:00Z");
    NOT_HOLDS(bad_start, "2026-12-24T10:00:00Z");
    NOT_HOLDS(backwards, "2026-12-24T10:00:00Z");
    NOT_HOLDS(bad_end, "2026-12-24T10:00:00Z");
    CHECK(!amf_mbsr_recur_time_holds(NULL, at("2026-12-24T10:00:00Z")));
}

int main(void)
{
    test_62a84df6b3d5_a_daily_period_repeats_every_day_until_the_end_of_the_recurrence();
    test_62a84df6b3d5_a_weekly_period_occurs_on_the_days_of_the_week();
    test_62a84df6b3d5_a_monthly_or_yearly_period_occurs_on_the_dates_and_the_weeks();
    test_62a84df6b3d5_the_window_that_is_alone_or_open_or_absent_or_not_valid();

    printf("amf-mbsr-recur: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
