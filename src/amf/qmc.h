/*
 * Signalling based activation of QoE measurement collection (QMC) in the AMF.
 *
 * The AMF takes the QMC job of a UE from its Access and Mobility Subscription Data (attribute qmcConfigInfo,
 * TS 29.503 V19.7.0 table 6.1.6.2.4-1) and gives it to the NG-RAN node as the QMC Configuration Information IE
 * of TS 38.413 V19.4.0 clause 9.3.1.223.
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

#ifndef AMF_QMC_H
#define AMF_QMC_H

#include "ogs-sbi.h"
#include "ogs-ngap.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The QMC Configuration Information of \p job, as the IE of an INITIAL CONTEXT SETUP REQUEST or of a
 * UE CONTEXT MODIFICATION REQUEST; NULL if \p job is NULL or cannot be carried, and then an error is logged with
 * the reason. The caller owns the result, which is freed with the message it is put in.
 *
 * \p serving_plmn_id is the PLMN of the UE's current TAI: the NR cell identities of the area scope have no PLMN
 * of their own in TS 29.571, and the NR CGI of NGAP needs one. \p supi is only used in the log.
 *
 * A job is carried only if every mandatory IE of TS 38.413 V19.4.0 clause 9.3.1.224 can be filled from it: the QoE
 * reference, the service type and the IP address of the measurement collection entity (qoeReference, serviceType
 * and qoeCollectionEntityAddress, of which the last two are optional in TS 29.571 V19.8.0 table 5.6.4.7-1).
 */
struct NGAP_QMCConfigInfo;
struct NGAP_QMCConfigInfo *amf_qmc_build_config_info(
        const OpenAPI_qmc_config_info_t *job,
        const ogs_plmn_id_t *serving_plmn_id, const char *supi);

/*
 * The QoE Reference of \p job as the six octets of TS 38.413 V19.4.0 clause 9.3.1.224, into \p reference. False
 * (with an error logged) if the job has no reference or it is not of the pattern of TS 29.571 V19.8.0 clause 5.6.2
 * "QoeReference".
 */
bool amf_qmc_reference_to_octets(const OpenAPI_qmc_config_info_t *job, uint8_t reference[6]);

#ifdef __cplusplus
}
#endif

#endif /* AMF_QMC_H */
