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

#ifndef UDM_SUBSCRIPTION_DATA_SETS_H
#define UDM_SUBSCRIPTION_DATA_SETS_H

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The SubscriptionDataSets that the Nudm_SDM service gives for a GET of the subscription data with dataset-names
 * (TS 29.503 clause 6.1.3.11) from the ProvisionedDataSets that the UDR gave (TS 29.505 clause 5.4.2.8). The two types name
 * most of their members alike (amData, smfSelData, smData) but not the 5MBS subscription data: it is mbsSubscriptionData
 * on Nudr and mbsData on Nudm. Only the data sets that the UDR of this code base gives are taken over: AM, SMF_SEL, SM and
 * MBS. The caller frees the result with OpenAPI_subscription_data_sets_free().
 */
OpenAPI_subscription_data_sets_t *udm_subscription_data_sets_from_provisioned(
        const OpenAPI_provisioned_data_sets_t *provisioned);

#ifdef __cplusplus
}
#endif

#endif
