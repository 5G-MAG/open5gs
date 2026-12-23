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

OpenAPI_mbs_subscription_data_t *udr_mbs_subscription_data_build(const ogs_subscription_data_t *subscription_data)
{
    ogs_assert(subscription_data);

    /*
     * The list of the sessions that are eligible for MBS assistance is given when the record has one (O, 1..N: never an
     * empty list), whether or not the UE is allowed to join.
     * Basis: 3GPP TS 29.503 V19.7.0, clause 6.1.6.2.84.
     */
    return OpenAPI_mbs_subscription_data_create(
            true, subscription_data->mbs_allowed,
            session_id_list_build(subscription_data->mbs_allowed_session_id,
                subscription_data->num_of_mbs_allowed_session_id),
            session_id_list_build(subscription_data->ue_mbs_assistance_info,
                subscription_data->num_of_ue_mbs_assistance_info));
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
