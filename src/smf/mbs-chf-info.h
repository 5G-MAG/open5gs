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

#ifndef SMF_MBS_CHF_INFO_H
#define SMF_MBS_CHF_INFO_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The information about an MBS session that its Charging Data Requests carry (TS 32.279 V19.0.0 tables 6.1.1.2-1, 6.2.1.2-1
 * and 6.2.1.3-1). Each one is NULL when the MB-SMF does not have it.
 *
 * [Not implemented] Jaime (UPV): the MB-UPF ID and the UPF IDs of the Established Connection Information and of the service
 * area, which TS 32.291 V19.7.0 makes NF instance IDs. The MB-SMF knows its MB-UPFs by their N4mb address, without an NF
 * instance ID; and an SMF gives the N19mb tunnel of its UPF without the UPF: the ContextUpdateReqData of TS 29.532
 * has no attribute for it. */

/* The MB-SMF, or the SMF when it is not an NF of its own */
OpenAPI_nf_identification_t *smf_mbs_chf_nf_consumer(void);
/* Tenant Identifier: "can hold the identifier of the AF application identifier" */
char *smf_mbs_chf_tenant_identifier(const smf_mbs_sess_t *mbs_sess);
/* "MBS service area provided by AF ..., or a list of gNBs and UPFs that have established tunnels with MB-UPFs" */
OpenAPI_service_area_t *smf_mbs_chf_service_area(smf_mbs_sess_t *mbs_sess);
OpenAPI_serving_network_function_id_t *smf_mbs_chf_serving_amf(smf_mbs_sess_t *mbs_sess);
/* The QoS of the only QoS flow of the session */
OpenAPI_qos_data_t *smf_mbs_chf_qos(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_CHF_INFO_H */
