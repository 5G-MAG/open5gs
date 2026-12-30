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
#include "nas-path.h"
#include "ngap-path.h"
#include "sbi-path.h"

/* === Subscription === */

#define SECONDS_OF_DAY 86400
#define MAX_DAYS_OF_RECURRENCE 366

static bool allowed_in(const OpenAPI_mbsr_location_info_t *location, const ogs_5gs_tai_t *tai);
static bool area_code_has(const char *code, const ogs_5gs_tai_t *tai);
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

    OpenAPI_list_for_each(location->mbsr_location_areas, node)
        if (node->data && area_code_has(node->data, tai))
            return true;
    return false;
}

/*
 * TS 29.503 V19.7.0 table 6.1.6.2.109-1: “Area Codes that can be interpreted by AMF into TAIs”
 *
 * TS 29.571 V19.8.0 table 5.4.2-1: “Values are operator specific.”
 *
 * [Implementation-defined] Jaime (UPV): their TAIs are configured. An MBSR is not authorized in a code without them.
 */
static bool area_code_has(const char *code, const ogs_5gs_tai_t *tai)
{
    bool known = false;
    int i;

    for (i = 0; i < amf_self()->mbsr.num_of_area_code; i++) {
        const struct amf_mbsr_area_code_s *area_code = &amf_self()->mbsr.area_code[i];

        if (strcmp(area_code->code, code))
            continue;
        known = true;
        if (area_code->tai.tac.v == tai->tac.v &&
                memcmp(&area_code->tai.plmn_id, &tai->plmn_id, OGS_PLMN_ID_LEN) == 0)
            return true;
    }
    if (!known)
        ogs_warn("MBSR operation restricted to the Area Code `%s`, which is not configured", code);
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

static int registration_area(amf_ue_t *amf_ue, ogs_5gs_tai_t *tai);
static void told(amf_ue_t *amf_ue, bool authorized);
static void start_timer(amf_ue_t *amf_ue, ogs_time_t duration);
static void wait_for_a_change(amf_ue_t *amf_ue, ogs_time_t now, ogs_time_t change);

void amf_mbsr_registering(amf_ue_t *amf_ue, bool mobile_iab)
{
    ogs_assert(amf_ue);

    amf_ue->mbsr.registered = mobile_iab && amf_self()->mbsr.supported;
    if (amf_ue->nas.registration.value == OGS_NAS_5GS_REGISTRATION_TYPE_INITIAL && amf_ue->mbsr.timer) {
        ogs_timer_stop(amf_ue->mbsr.timer);
        amf_ue->mbsr.deregistration.pending = false;
    }
}

bool amf_mbsr_registration_refused(amf_ue_t *amf_ue)
{
    ogs_assert(amf_ue);

    return amf_ue->mbsr.registered && amf_self()->mbsr.reject_unauthorized &&
        !amf_mbsr_allowed(amf_ue->mbsr.subscription, &amf_ue->nr_tai, ogs_time_now(), NULL);
}

void amf_mbsr_authorize(amf_ue_t *amf_ue)
{
    ogs_time_t now = ogs_time_now(), change = 0;

    ogs_assert(amf_ue);

    if (!amf_ue->mbsr.registered)
        return;
    if (amf_ue->mbsr.deregistration.pending) {
        told(amf_ue, false);
        return;
    }
    told(amf_ue, amf_mbsr_allowed(amf_ue->mbsr.subscription, &amf_ue->nr_tai, now, &change));
    wait_for_a_change(amf_ue, now, change);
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

/* Of the MBSR: it has up to OGS_MAX_NUM_OF_TAI */
static int registration_area(amf_ue_t *amf_ue, ogs_5gs_tai_t *tai)
{
    ogs_5gs_tai_t all[AMF_MAX_NUM_OF_RA_TAI];
    int num = amf_registration_area_tai(amf_ue, all, AMF_MAX_NUM_OF_RA_TAI);

    ogs_assert(num <= OGS_MAX_NUM_OF_TAI);
    memcpy(tai, all, num * sizeof(all[0]));
    return num;
}

bool amf_mbsr_without_pdu_session(amf_ue_t *amf_ue)
{
    amf_sess_t *sess = NULL;

    ogs_assert(amf_ue);

    if (!amf_ue->mbsr.registered)
        return false;
    ogs_list_for_each(&amf_ue->sess_list, sess)
        if (SESSION_CONTEXT_IN_SMF(sess))
            return false;
    return true;
}

/* What the message that is being built tells the MBSR and its NG-RAN node */
static void told(amf_ue_t *amf_ue, bool authorized)
{
    amf_ue->mbsr.authorized = authorized;
    amf_ue->mbsr.num_of_ra = registration_area(amf_ue, amf_ue->mbsr.ra);
    ogs_info("[%s] %s to operate as MBSR", amf_ue->supi, authorized ? "Authorized" : "Not authorized");
}

/* The event of the timer is handled out of it, with the id of the UE context */
static void start_timer(amf_ue_t *amf_ue, ogs_time_t duration)
{
    if (!amf_ue->mbsr.timer)
        amf_ue->mbsr.timer = ogs_timer_add(
                ogs_app()->timer_mgr, amf_timer_mbsr_expire, OGS_UINT_TO_POINTER(amf_ue->id));
    if (!amf_ue->mbsr.timer) {
        ogs_error("[%s] No timer for the authorization of the MBSR", amf_ue->supi);
        return;
    }
    ogs_timer_start(amf_ue->mbsr.timer, duration);
}

/* \p change is 0 if no time restriction starts or ends. It is looked at each hour: the clock may be set meanwhile. */
static void wait_for_a_change(amf_ue_t *amf_ue, ogs_time_t now, ogs_time_t change)
{
    if (change)
        start_timer(amf_ue, ogs_max(ogs_time_from_msec(1), ogs_min(change - now, ogs_time_from_sec(3600))));
    else if (amf_ue->mbsr.timer)
        ogs_timer_stop(amf_ue->mbsr.timer);
}

/* === Change of the authorization of a registered MBSR === */

/* Until the procedure that the UE has under way ends */
#define RETRY_TIME ogs_time_from_sec(1)

static bool is_busy(amf_ue_t *amf_ue);
static void release_management_sessions(amf_ue_t *amf_ue);
static void deregister(amf_ue_t *amf_ue);

/*
 * TS 23.501 V19.9.0 clause 5.35A.4: "Based on the operator configuration, the AMF may use either Deregistration (with
 * re-registration required indication) or the UE Configuration Update procedure to inform the MBSR regarding the updated
 * authorization status".
 */
void amf_mbsr_check(amf_ue_t *amf_ue)
{
    gmm_configuration_update_command_param_t param;
    ogs_5gs_tai_t ra[OGS_MAX_NUM_OF_TAI];
    ogs_time_t now = ogs_time_now(), change = 0;
    bool authorized;
    int r, num;

    ogs_assert(amf_ue);

    if (!amf_ue->mbsr.registered || amf_ue->mbsr.deregistration.pending)
        return;
    if (is_busy(amf_ue)) {
        start_timer(amf_ue, RETRY_TIME);
        return;
    }
    /* TS 23.502 V19.10.0 clause 4.2.4.2: "If a UE is in CM-IDLE, the AMF can wait until the UE is in CM-CONNECTED
     * state". A registration or a service request of it ends here again. */
    if (!OGS_FSM_CHECK(&amf_ue->sm, gmm_state_registered) || !CM_CONNECTED(amf_ue))
        return;

    authorized = amf_mbsr_allowed(amf_ue->mbsr.subscription, &amf_ue->nr_tai, now, &change);
    if (authorized != amf_ue->mbsr.authorized) {
        if (!authorized && amf_self()->mbsr.reject_unauthorized) {
            amf_sbi_send_network_initiated_deregistration(
                    amf_ue, OpenAPI_deregistration_reason_NULL, AMF_MBSR_REJECT_CAUSE);
            return;
        }
        if (amf_self()->mbsr.deregister_to_update) {
            amf_sbi_send_network_initiated_deregistration(
                    amf_ue, OpenAPI_deregistration_reason_REREGISTRATION_REQUIRED, 0);
            return;
        }
    }

    num = registration_area(amf_ue, ra);
    if (authorized != amf_ue->mbsr.authorized || num != amf_ue->mbsr.num_of_ra ||
            memcmp(ra, amf_ue->mbsr.ra, num * sizeof(ra[0]))) {
        told(amf_ue, authorized);
        memset(&param, 0, sizeof(param));
        /* TS 24.501 V19.8.0 clause 5.4.4.2: "Acknowledgement shall be requested for all parameters except when only NITZ
         * information is included." */
        param.acknowledgement_requested = 1;
        param.mbsr = 1;
        r = nas_5gs_send_configuration_update_command(amf_ue, &param);
        ogs_expect(r == OGS_OK);
    }
    if (!amf_ue->mbsr.authorized)
        release_management_sessions(amf_ue);
    wait_for_a_change(amf_ue, now, change);
}

/*
 * TS 23.501 V19.9.0 clause 5.35A.4: “If a PDU session is used to provide OAM access for MBSR when it is not authorized but remains registered, the AMF of the MBSR (IAB-UE) may notify the SMF serving the PDU session for O&M access to trigger the release of the PDU Session.”
 * [Implementation-defined] Jaime (UPV): they are the ones of the DNNs that are configured.
 */
static void release_management_sessions(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);
    amf_sess_t *sess = NULL;
    int r, i;

    ogs_list_for_each(&amf_ue->sess_list, sess) {
        amf_nsmf_pdusession_sm_context_param_t param;
        bool is_one = false;

        for (i = 0; i < amf_self()->mbsr.num_of_management_dnn; i++)
            if (sess->dnn && !ogs_strcasecmp(sess->dnn, amf_self()->mbsr.management_dnn[i]))
                is_one = true;
        if (!is_one || !SESSION_CONTEXT_IN_SMF(sess) || sess->mbsr_releasing)
            continue;

        /* TS 29.502 V19.8.0 clause 5.2.2.3.27 */
        memset(&param, 0, sizeof(param));
        param.release = 1;
        param.cause = OpenAPI_cause_REL_DUE_TO_MBSR_NOT_AUTHORIZED;
        sess->mbsr_releasing = true;
        ogs_info("[%s:%d] PDU session of an MBSR that is not authorized: asking for its release", amf_ue->supi, sess->psi);
        r = amf_sess_sbi_discover_and_send(OpenAPI_service_name_nsmf_pdusession, NULL,
                amf_nsmf_pdusession_build_update_sm_context, ran_ue, sess,
                AMF_UPDATE_SM_CONTEXT_MBSR_NOT_AUTHORIZED, &param);
        ogs_expect(r == OGS_OK);
    }
}

static bool is_busy(amf_ue_t *amf_ue)
{
    ran_ue_t *ran_ue = ran_ue_find_by_id(amf_ue->ran_ue_id);

    return OGS_FSM_CHECK(&amf_ue->sm, gmm_state_authentication) ||
        OGS_FSM_CHECK(&amf_ue->sm, gmm_state_security_mode) ||
        OGS_FSM_CHECK(&amf_ue->sm, gmm_state_initial_context_setup) ||
        (ran_ue && (amf_ue->t3555.pkbuf || ran_ue_find_by_id(ran_ue->target_ue_id) ||
            (ran_ue->initial_context_setup_request_sent && !ran_ue->initial_context_setup_response_received)));
}

/* The path of a change is "", the whole data, or that of mbsrOperationAllowed or of one of its attributes */
int amf_mbsr_apply_change(amf_ue_t *amf_ue, const OpenAPI_change_item_t *change, bool *changed)
{
    static const char own_path[] = "/mbsrOperationAllowed";
    OpenAPI_mbsr_operation_allowed_t *subscription = NULL;
    const char *attribute = NULL;
    char *text = NULL;
    cJSON *json = NULL;
    bool removed;

    ogs_assert(amf_ue);
    ogs_assert(change);
    ogs_assert(changed);

    if (!change->path)
        return OGS_OK;
    if (change->path[0]) {
        if (strncmp(change->path, own_path, strlen(own_path)))
            return OGS_OK;
        attribute = change->path + strlen(own_path);
        if (*attribute && *attribute != '/')
            return OGS_OK;
        attribute = *attribute ? attribute + 1 : NULL;
    }

    removed = change->op == OpenAPI_change_type__REMOVE;
    if (!removed) {
        if ((change->op != OpenAPI_change_type_ADD && change->op != OpenAPI_change_type_REPLACE) ||
                !change->new_value || !change->new_value->json) {
            /* the changes of the whole data are of all of its attributes */
            if (!change->path[0])
                return OGS_OK;
            goto fail;
        }
        json = change->new_value->json;
        if (!change->path[0])
            json = cJSON_GetObjectItemCaseSensitive(json, own_path + 1);
    }

    if (attribute) {
        cJSON *value = json;

        if (!amf_ue->mbsr.subscription || !*attribute || strchr(attribute, '/'))
            goto fail;
        json = OpenAPI_mbsr_operation_allowed_convertToJSON(amf_ue->mbsr.subscription);
        ogs_assert(json);
        cJSON_DeleteItemFromObjectCaseSensitive(json, attribute);
        if (!removed)
            cJSON_AddItemToObject(json, attribute, cJSON_Duplicate(value, true));
        /* only the text gives a value to the booleans that the model reads */
        text = cJSON_PrintUnformatted(json);
        ogs_assert(text);
        cJSON_Delete(json);
        json = cJSON_Parse(text);
        cJSON_free(text);
        subscription = OpenAPI_mbsr_operation_allowed_parseFromJSON(json);
        cJSON_Delete(json);
        if (!subscription)
            goto fail;
    } else if (json && !cJSON_IsNull(json)) {
        if (!cJSON_IsObject(json))
            goto fail;
        subscription = OpenAPI_mbsr_operation_allowed_parseFromJSON(json);
        if (!subscription)
            goto fail;
    }

    if (subscription || amf_ue->mbsr.subscription)
        *changed = true;
    if (amf_ue->mbsr.subscription)
        OpenAPI_mbsr_operation_allowed_free(amf_ue->mbsr.subscription);
    amf_ue->mbsr.subscription = subscription;
    return OGS_OK;

fail:
    ogs_error("[%s] Cannot apply the change of %s", amf_ue->supi, change->path);
    return OGS_ERROR;
}

void amf_mbsr_timer_expired(amf_ue_t *amf_ue)
{
    if (!amf_ue)
        return;
    if (!amf_ue->mbsr.deregistration.pending) {
        amf_mbsr_check(amf_ue);
    } else if (OGS_FSM_CHECK(&amf_ue->sm, gmm_state_registered)) {
        ogs_warn("[%s] The NG-RAN node has not released the MBSR", amf_ue->supi);
        deregister(amf_ue);
    } else {
        amf_ue->mbsr.deregistration.pending = false;
    }
}

/* === Deregistration of an authorized MBSR === */

/*
 * TS 23.501 V19.9.0 clause 5.35A.4: "If the Network-initiated Deregistration procedure is triggered for MBSR (IAB-UE)
 * that is registered with authorization to act as MBSR, the AMF sends the UE Context Modification message to the NG-RAN
 * (i.e. the IAB-donor gNB) and updates the NG-RAN with the authorization indication as not authorized." The
 * deregistration follows the UE CONTEXT RELEASE REQUEST of the node or the timer.
 */
bool amf_mbsr_deregistering(amf_ue_t *amf_ue, OpenAPI_deregistration_reason_e reason, ogs_nas_5gmm_cause_t gmm_cause)
{
    int r;

    ogs_assert(amf_ue);

    if (amf_ue->mbsr.registered && amf_ue->mbsr.authorized && CM_CONNECTED(amf_ue)) {
        amf_ue->mbsr.authorized = false;
        r = ngap_send_ue_context_modification_mobile_iab(amf_ue);
        ogs_expect(r == OGS_OK);
        start_timer(amf_ue, ogs_time_from_sec(amf_self()->mbsr.release_time));
        /* without a timer it cannot wait */
        amf_ue->mbsr.deregistration.pending = amf_ue->mbsr.timer != NULL;
    }
    if (amf_ue->mbsr.deregistration.pending) {
        /* the last reason counts */
        amf_ue->mbsr.deregistration.reason = reason;
        amf_ue->mbsr.deregistration.gmm_cause = gmm_cause;
        return true;
    }

    if (amf_ue->mbsr.timer)
        ogs_timer_stop(amf_ue->mbsr.timer);
    amf_ue->mbsr.registered = false;
    return false;
}

bool amf_mbsr_released_by_the_node(amf_ue_t *amf_ue, const NGAP_Cause_t *cause)
{
    ogs_assert(amf_ue);
    ogs_assert(cause);

    if (!amf_ue->mbsr.deregistration.pending || cause->present != NGAP_Cause_PR_nas ||
            cause->choice.nas != NGAP_CauseNas_mobile_IAB_not_authorized)
        return false;
    deregister(amf_ue);
    return true;
}

/* The deregistration that waited for the node */
static void deregister(amf_ue_t *amf_ue)
{
    amf_ue->mbsr.deregistration.pending = false;
    amf_sbi_send_network_initiated_deregistration(
            amf_ue, amf_ue->mbsr.deregistration.reason, amf_ue->mbsr.deregistration.gmm_cause);
}
