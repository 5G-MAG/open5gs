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

#ifdef __cplusplus
}
#endif

#endif
