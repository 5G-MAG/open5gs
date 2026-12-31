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

#include "subscription-data-sets.h"

OpenAPI_subscription_data_sets_t *udm_subscription_data_sets_from_provisioned(
        const OpenAPI_provisioned_data_sets_t *provisioned)
{
    OpenAPI_subscription_data_sets_t *sets = NULL;

    ogs_assert(provisioned);

    sets = ogs_calloc(1, sizeof(*sets));
    ogs_assert(sets);

    if (provisioned->am_data)
        sets->am_data = OpenAPI_access_and_mobility_subscription_data_copy(
                NULL, provisioned->am_data);
    if (provisioned->smf_sel_data)
        sets->smf_sel_data = OpenAPI_smf_selection_subscription_data_copy(
                NULL, provisioned->smf_sel_data);
    if (provisioned->sm_data)
        sets->sm_data = OpenAPI_sm_subs_data_copy(NULL, provisioned->sm_data);

    if (provisioned->mbs_subscription_data) {
        cJSON *json = NULL, *parsed = NULL;
        char *text = NULL;

        /*
         * The 5MBS subscription data is mbsSubscriptionData of the
         * provisioned data and mbsData of the subscription data. The generated
         * model types the two apart, so the data goes through its JSON text
         * (the parser of the generated code reads a boolean from valueint,
         * which only cJSON_Parse() sets).
         * Basis: 3GPP TS 29.503 V19.7.0, clause 6.1.6.2.15.
         */
        json = OpenAPI_mbs_subscription_data_1_convertToJSON(
                provisioned->mbs_subscription_data);
        if (json) {
            text = cJSON_PrintUnformatted(json);
            cJSON_Delete(json);
        }
        if (text) {
            parsed = cJSON_Parse(text);
            cJSON_free(text);
        }
        if (parsed) {
            sets->mbs_data = OpenAPI_mbs_subscription_data_parseFromJSON(
                    parsed);
            cJSON_Delete(parsed);
        }
        if (!sets->mbs_data)
            ogs_error("The 5MBS subscription data cannot be converted");
    }

    return sets;
}
