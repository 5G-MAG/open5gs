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


#ifndef UDR_MBS_DATA_H
#define UDR_MBS_DATA_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The resources of the Nudr_DataRepository service that have MBS data: the 5MBS subscription data of a UE, the provisioned parameters and who
 * may provision them, the multicast MBS groups, and the policy control data of the MBS sessions; and those that translate the identities of the
 * UEs and of the groups. The request is answered.
 */
void udr_mbs_data_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request);
/* The request is for one of them */
bool udr_mbs_data_is_resource(const ogs_sbi_message_t *recvmsg);

/* The MbsSubscriptionData of a UE, to be deleted; NULL if there is no such UE or if the database fails */
cJSON *udr_mbs_subscription_data(const char *ue_id);

/* The Internal Group IDs of the groups of a UE, to be freed; NULL if there are none */
OpenAPI_list_t *udr_internal_group_ids(const char *ue_id);

#ifdef __cplusplus
}
#endif

#endif /* UDR_MBS_DATA_H */
