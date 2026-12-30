/*
 * Copyright (C) 2019,2020 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef UDR_NUDR_HANDLER_H
#define UDR_NUDR_HANDLER_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

bool udr_nudr_dr_handle_subscription_authentication(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);
bool udr_nudr_dr_handle_subscription_context(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);
bool udr_nudr_dr_handle_subscription_provisioned(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

bool udr_nudr_dr_handle_policy_data(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

bool udr_nudr_dr_handle_application_data(
        ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/*
 * The MbsrOperationAllowed of the Access and Mobility Subscription data of a UE, from the JSON text that the subscriber document holds
 * (ogs_subscription_data_t.mbsr_operation_allowed); NULL when there is none or the text is not an MbsrOperationAllowed. To be freed
 * with OpenAPI_mbsr_operation_allowed_free().
 */
OpenAPI_mbsr_operation_allowed_t *udr_mbsr_operation_allowed(const char *supi, const char *json);

/*
 * The CagData of the Access and Mobility Subscription data of a UE, from the JSON text that the subscriber document holds
 * (ogs_subscription_data_t.cag_data); NULL when there is none or the text is not a CagData. To be freed with
 * OpenAPI_cag_data_free().
 */
OpenAPI_cag_data_t *udr_cag_data(const char *supi, const char *json);

#ifdef __cplusplus
}
#endif

#endif /* UDR_NUDR_HANDLER_H */
