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


#ifndef UDM_MBS_DATA_H
#define UDM_MBS_DATA_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The "mbs_group" section of the configuration: how the Internal Group IDs of the multicast MBS groups are made */
int udm_mbs_parse_config(ogs_yaml_iter_t *parent);

/* The Nudm_ParameterProvision service, for the MBS data (TS 29.503 clause 5.6): the request is answered, now or when the UDR answers */
void udm_mbs_provision_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request);

/*
 * The resources of the Nudm_SDM service that translate the identities of a UE and of a group (TS 29.503 clauses 5.2.2.2.10 and 5.2.2.2.14): the
 * request is answered when the UDR answers
 */
bool udm_identity_is_resource(const ogs_sbi_message_t *recvmsg);
void udm_identity_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request);

/* The MBS subscription data of a UE that the UDR gave to answer a consumer */
void udm_mbs_data_read(udm_ue_t *udm_ue, OpenAPI_mbs_subscription_data_t *MbsSubscriptionData);
/* A consumer subscribed to the changes of the data of a UE: the subscription is for the MBS subscription data if it has its URI */
void udm_mbs_data_subscribed(udm_sdm_subscription_t *subscription, OpenAPI_list_t *monitored_resource_uris);

/* The answer of the UDR to a request of an object of the type OGS_SBI_OBJ_MBS_DATA_TYPE. The transaction is removed. */
void udm_mbs_data_handle_response(ogs_sbi_xact_t *xact, ogs_sbi_message_t *recvmsg, const char *content);
/* There is no UDR for it, or no answer */
void udm_mbs_data_handle_no_response(ogs_sbi_xact_t *xact);
void udm_mbs_data_timeout(ogs_pool_id_t id);

void udm_mbs_data_final(void);

#ifdef __cplusplus
}
#endif

#endif /* UDM_MBS_DATA_H */
