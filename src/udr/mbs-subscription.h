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

#ifndef UDR_MBS_SUBSCRIPTION_H
#define UDR_MBS_SUBSCRIPTION_H

#include "ogs-core.h"
#include "ogs-app.h"
#include "ogs-sbi.h"
#include "ogs-dbi.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBS subscription data of a UE as the UDR gives it (MbsSubscriptionData of TS 29.503 clause 6.1.6.2.84), built from the
 * subscriber record that the database library reads (assumption A-D8: the data is an element of the subscriber document,
 * next to the access and mobility data and the session management data). The functions take the record as an argument and
 * need no database, so that the unit test runs on a record filled in memory.
 */

/* The data of the 5mbs-data resource (TS 29.505 clause 5.2.46); the caller frees it with udr_mbs_subscription_data_free() */
OpenAPI_mbs_subscription_data_t *udr_mbs_subscription_data_build(const ogs_subscription_data_t *subscription_data);
void udr_mbs_subscription_data_free(OpenAPI_mbs_subscription_data_t *data);

/*
 * The same data as the "mbsSubscriptionData" of the ProvisionedDataSets (TS 29.505 clause 5.4.2.8), which the generated
 * model types apart from the MbsSubscriptionData above; the caller frees it with udr_mbs_subscription_data_1_free().
 */
OpenAPI_mbs_subscription_data_1_t *udr_mbs_subscription_data_1_build(const ogs_subscription_data_t *subscription_data);
void udr_mbs_subscription_data_1_free(OpenAPI_mbs_subscription_data_1_t *data);

/*
 * Whether the record has MBS subscription data: the data set "MBS" is part of "all provisioned data sets" only then (a UE
 * with no MBS data is a UE that is not allowed, which is the default of mbsAllowed).
 */
bool udr_mbs_subscription_data_provisioned(const ogs_subscription_data_t *subscription_data);

/*
 * The MbsrOperationAllowed of the access and mobility subscription data (TS 29.503 clause 6.1.6.2.103) from the JSON text
 * that the record keeps (mbsr_operation_allowed), or NULL when the text is none, or is not a valid MbsrOperationAllowed: a UE
 * whose MBSR data is invalid is not given MBSR operation, which is the default (false). The caller frees it with
 * OpenAPI_mbsr_operation_allowed_free().
 */
OpenAPI_mbsr_operation_allowed_t *udr_mbsr_operation_allowed_build(const char *supi, const char *json);

#ifdef __cplusplus
}
#endif

#endif
