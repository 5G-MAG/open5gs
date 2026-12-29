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

#include "mbs-subscription.h"

/* the log domain of the SBI library, which is installed wherever the data is built (the UDR and the unit test) */
#undef OGS_LOG_DOMAIN
#define OGS_LOG_DOMAIN __ogs_sbi_domain

/* The MBS Session ID of a TMGI, as the record keeps it (the strings of the TMGI) */
static OpenAPI_mbs_session_id_t *session_id_build(const ogs_mbs_allowed_session_id_t *id)
{
    OpenAPI_plmn_id_t *plmn_id = NULL;
    OpenAPI_tmgi_t *tmgi = NULL;

    plmn_id = OpenAPI_plmn_id_create(ogs_strdup(id->mcc), ogs_strdup(id->mnc));
    ogs_assert(plmn_id);
    tmgi = OpenAPI_tmgi_create(ogs_strdup(id->mbs_service_id), plmn_id);
    ogs_assert(tmgi);
    return OpenAPI_mbs_session_id_create(tmgi, NULL, NULL);
}

static OpenAPI_list_t *session_id_list_build(const ogs_mbs_allowed_session_id_t *ids, int num)
{
    OpenAPI_list_t *list = NULL;
    int i;

    if (num <= 0)
        return NULL;

    list = OpenAPI_list_create();
    ogs_assert(list);
    for (i = 0; i < num; i++)
        OpenAPI_list_add(list, session_id_build(&ids[i]));
    return list;
}

/* Whether the GPSI of one of the MSISDNs of the record is in the list of GPSIs (array of strings) */
static bool list_has_gpsi_of(const ogs_subscription_data_t *subscription_data, const cJSON *list)
{
    const cJSON *item;
    int i;

    cJSON_ArrayForEach(item, list) {
        if (!cJSON_IsString(item))
            continue;
        for (i = 0; i < subscription_data->num_of_msisdn; i++) {
            char *gpsi = ogs_msprintf("%s-%s", OGS_ID_GPSI_TYPE_MSISDN, subscription_data->msisdn[i].bcd);
            bool same = gpsi && !strcmp(gpsi, item->valuestring);

            ogs_free(gpsi);
            if (same)
                return true;
        }
    }
    return false;
}

/*
 * The MBS Session ID of the mbsAssistanceInfo in the PpData of the UE, when the UE is eligible: it is in the list of UEs, or
 * there is no list (all the UEs of the group that the information was provisioned for). NULL otherwise.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.9.
 */
static OpenAPI_mbs_session_id_t *pp_data_session(const ogs_subscription_data_t *subscription_data)
{
    cJSON *pp_data, *info, *session, *list;
    OpenAPI_mbs_session_id_t *id = NULL;

    if (!subscription_data->pp_data)
        return NULL;
    pp_data = cJSON_Parse(subscription_data->pp_data);
    info = pp_data ? cJSON_GetObjectItemCaseSensitive(pp_data, "mbsAssistanceInfo") : NULL;
    session = info ? cJSON_GetObjectItemCaseSensitive(info, "mbsSessionId") : NULL;
    list = info ? cJSON_GetObjectItemCaseSensitive(info, "assistanceInfo") : NULL;
    if (cJSON_IsObject(session) && (!list || list_has_gpsi_of(subscription_data, list)))
        id = OpenAPI_mbs_session_id_parseFromJSON(session);
    cJSON_Delete(pp_data);
    return id;
}

/* Whether the list holds an MBS Session ID of the same JSON as id */
static bool list_has_session(OpenAPI_list_t *list, OpenAPI_mbs_session_id_t *id)
{
    OpenAPI_lnode_t *node;
    cJSON *wanted = OpenAPI_mbs_session_id_convertToJSON(id);
    bool found = false;

    OpenAPI_list_for_each(list, node) {
        cJSON *item = OpenAPI_mbs_session_id_convertToJSON(node->data);

        if (item && wanted && ogs_sbi_json_is_equal(item, wanted))
            found = true;
        cJSON_Delete(item);
    }
    cJSON_Delete(wanted);
    return found;
}

/*
 * The MBS Session IDs of the 5mbsAuthorizationInfo in the PpData of the UE are added to the list: the sessions that the AF
 * authorized for it, as part of its MBS subscription data. A session that the list has is not added again.
 * Basis: 3GPP TS 23.247 V19.3.0, clause 7.2.9.
 */
static OpenAPI_list_t *add_pp_data_authorized_sessions(const ogs_subscription_data_t *subscription_data, OpenAPI_list_t *list)
{
    cJSON *pp_data, *auth, *ids, *session;

    if (!subscription_data->pp_data)
        return list;
    pp_data = cJSON_Parse(subscription_data->pp_data);
    auth = pp_data ? cJSON_GetObjectItemCaseSensitive(pp_data, "5mbsAuthorizationInfo") : NULL;
    ids = auth ? cJSON_GetObjectItemCaseSensitive(auth, "5mbsSessionIds") : NULL;
    cJSON_ArrayForEach(session, ids) {
        OpenAPI_mbs_session_id_t *id = cJSON_IsObject(session) ? OpenAPI_mbs_session_id_parseFromJSON(session) : NULL;

        if (!id)
            continue;
        if (!list) {
            list = OpenAPI_list_create();
            ogs_assert(list);
        }
        if (list_has_session(list, id))
            OpenAPI_mbs_session_id_free(id);
        else
            OpenAPI_list_add(list, id);
    }
    cJSON_Delete(pp_data);
    return list;
}

OpenAPI_mbs_subscription_data_t *udr_mbs_subscription_data_build(const ogs_subscription_data_t *subscription_data)
{
    OpenAPI_list_t *assistance = NULL, *allowed = NULL;
    OpenAPI_mbs_session_id_t *from_pp_data = NULL;

    ogs_assert(subscription_data);

    assistance = session_id_list_build(subscription_data->ue_mbs_assistance_info,
            subscription_data->num_of_ue_mbs_assistance_info);

    /* the assistance that the AF provisioned in the PpData of the UE is part of its MBS subscription data */
    from_pp_data = pp_data_session(subscription_data);
    if (from_pp_data) {
        if (!assistance) {
            assistance = OpenAPI_list_create();
            ogs_assert(assistance);
        }
        if (list_has_session(assistance, from_pp_data))
            OpenAPI_mbs_session_id_free(from_pp_data);
        else
            OpenAPI_list_add(assistance, from_pp_data);
    }

    /*
     * The list of the sessions that are eligible for MBS assistance is given when there is one (O, 1..N: never an empty
     * list), whether or not the UE is allowed to join.
     * Basis: 3GPP TS 29.503 V19.7.0, clause 6.1.6.2.84.
     */
    allowed = session_id_list_build(subscription_data->mbs_allowed_session_id,
            subscription_data->num_of_mbs_allowed_session_id);
    allowed = add_pp_data_authorized_sessions(subscription_data, allowed);
    return OpenAPI_mbs_subscription_data_create(true, subscription_data->mbs_allowed, allowed, assistance);
}

void udr_mbs_subscription_data_free(OpenAPI_mbs_subscription_data_t *data)
{
    OpenAPI_mbs_subscription_data_free(data);
}

OpenAPI_mbs_subscription_data_1_t *udr_mbs_subscription_data_1_build(const ogs_subscription_data_t *subscription_data)
{
    OpenAPI_mbs_subscription_data_t *data = NULL;
    OpenAPI_mbs_subscription_data_1_t *data_1 = NULL;
    cJSON *json = NULL, *parsed = NULL;
    char *text = NULL;

    /*
     * The generated model has the two types apart, with the same members: the one goes to the other through its JSON text
     * (the parser of the generated code reads a boolean from valueint, which only cJSON_Parse() sets).
     */
    data = udr_mbs_subscription_data_build(subscription_data);
    ogs_assert(data);
    json = OpenAPI_mbs_subscription_data_convertToJSON(data);
    udr_mbs_subscription_data_free(data);
    if (!json)
        return NULL;

    text = cJSON_PrintUnformatted(json);
    cJSON_Delete(json);
    if (!text)
        return NULL;

    parsed = cJSON_Parse(text);
    cJSON_free(text);
    if (!parsed)
        return NULL;

    data_1 = OpenAPI_mbs_subscription_data_1_parseFromJSON(parsed);
    cJSON_Delete(parsed);
    return data_1;
}

void udr_mbs_subscription_data_1_free(OpenAPI_mbs_subscription_data_1_t *data)
{
    OpenAPI_mbs_subscription_data_1_free(data);
}

bool udr_mbs_subscription_data_provisioned(const ogs_subscription_data_t *subscription_data)
{
    ogs_assert(subscription_data);

    return subscription_data->mbs_allowed ||
        subscription_data->num_of_mbs_allowed_session_id > 0 ||
        subscription_data->num_of_ue_mbs_assistance_info > 0;
}

/* A list that is given has at least one item (cardinality 1..N) */
static bool list_is_1_to_n(OpenAPI_list_t *list)
{
    return list && list->count >= 1;
}

OpenAPI_mbsr_operation_allowed_t *udr_mbsr_operation_allowed_build(const char *supi, const char *json)
{
    cJSON *item = NULL;
    OpenAPI_mbsr_operation_allowed_t *data = NULL;
    bool allowed;

    if (!json || !*json)
        return NULL;

    item = cJSON_Parse(json);
    if (!item) {
        ogs_error("[%s] %s is not JSON: the UE is not given MBSR operation", supi ? supi : "", OGS_MBSR_OPERATION_ALLOWED_STRING);
        return NULL;
    }
    data = OpenAPI_mbsr_operation_allowed_parseFromJSON(item);
    cJSON_Delete(item);
    if (!data) {
        ogs_error("[%s] %s is not an MbsrOperationAllowed (TS 29.503 table 6.1.6.2.103-1): the UE is not given MBSR operation",
                supi ? supi : "", OGS_MBSR_OPERATION_ALLOWED_STRING);
        return NULL;
    }

    allowed = data->is_mbsr_operation_allowed_ind && data->mbsr_operation_allowed_ind;

    if (!allowed) {
        /*
         * The location and the time that MBSR operation is restricted to mean something only when it is allowed.
         * Basis: 3GPP TS 29.503 V19.7.0, clause 6.1.6.2.103.
         */
        if (data->mbsr_location_info) {
            OpenAPI_mbsr_location_info_free(data->mbsr_location_info);
            data->mbsr_location_info = NULL;
        }
        if (data->mbsr_time_info) {
            OpenAPI_mbsr_time_info_free(data->mbsr_time_info);
            data->mbsr_time_info = NULL;
        }
    }

    if (data->mbsr_location_info) {
        /*
         * One of the two ways to give the coverage area, and only one: the list of TAIs, or the area codes.
         * Basis: 3GPP TS 29.503 V19.7.0, clause 6.1.6.2.109.
         */
        OpenAPI_mbsr_location_info_t *location = data->mbsr_location_info;
        bool tais = location->mbsr_location != NULL;
        bool areas = location->mbsr_location_areas != NULL;

        if (tais == areas ||
                (tais && !list_is_1_to_n(location->mbsr_location)) ||
                (areas && !list_is_1_to_n(location->mbsr_location_areas))) {
            ogs_error("[%s] The mbsrLocationInfo of %s does not have exactly one non-empty list of mbsrLocation and "
                    "mbsrLocationAreas (TS 29.503 table 6.1.6.2.109-1): the UE is not given MBSR operation",
                    supi ? supi : "", OGS_MBSR_OPERATION_ALLOWED_STRING);
            OpenAPI_mbsr_operation_allowed_free(data);
            return NULL;
        }
    }

    if (data->mbsr_time_info) {
        OpenAPI_mbsr_time_info_t *time = data->mbsr_time_info;

        if ((time->mbsr_time_window && !list_is_1_to_n(time->mbsr_time_window)) ||
                (time->mbsr_recur_time && !list_is_1_to_n(time->mbsr_recur_time))) {
            ogs_error("[%s] The mbsrTimeInfo of %s has an empty list (TS 29.503 table 6.1.6.2.110-1): "
                    "the UE is not given MBSR operation", supi ? supi : "", OGS_MBSR_OPERATION_ALLOWED_STRING);
            OpenAPI_mbsr_operation_allowed_free(data);
            return NULL;
        }
    }

    /* nothing was said (an object without a member, or not an object): nothing is given */
    if (!data->is_mbsr_operation_allowed_ind && !data->mbsr_location_info && !data->mbsr_time_info) {
        OpenAPI_mbsr_operation_allowed_free(data);
        return NULL;
    }

    return data;
}
