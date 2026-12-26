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

#include "sbi-path.h"
#ifndef SMF_PDU_CHARGING_H
#define SMF_PDU_CHARGING_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * PDU session charging of 5G multicast services (TS 32.255 V19.7.0 clause 5.2.2.24): the SMF tells the CHF when the UE joins and
 * leaves a multicast MBS session and when the delivery method changes, with the time of each method and the volume of 5GC
 * Individual MBS traffic delivery. Off unless smf.mbsPduSessionCharging is configured.
 *
 * [Implementation-defined] Jaime (UPV): this SMF charges a PDU session at a CHF for its multicast use only, so the first join
 * opens the charging session, not the establishment, and it lasts until the PDU session ends. The multicast service does not
 * wait for the CHF, and goes on without charging when the CHF refuses or does not answer.
 *
 * [Not implemented] Jaime (UPV): the charging of the other traffic of the PDU session (flow based, per QoS flow) and quota
 * management at a CHF: they are not of MBS.
 */

typedef struct smf_pdu_charging_s smf_pdu_charging_t;

/* \p rating_group (1 to 2147483647) is that of the used units; \p uri the apiRoot of the CHF, NULL to discover it at the NRF.
 * Returns false, changing nothing, when they are not acceptable. */
bool smf_pdu_charging_configure(const char *rating_group, const char *uri);

/* The MBS sessions of the PDU session, or how they are delivered, may have changed */
void smf_pdu_charging_update(smf_sess_t *sess);
/* The PDU session ends; the last volumes have been taken */
void smf_pdu_charging_release(smf_sess_t *sess);

/* The request \p xid removes the URR \p urr_id of the MBS session \p tmgi: its counts are not closed until it is answered */
void smf_pdu_charging_urr_removed(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint32_t urr_id, uint32_t xid);
void smf_pdu_charging_n4_answered(smf_sess_t *sess, uint32_t xid);
/* \p octets of downlink data by 5GC Individual MBS traffic delivery: of the MBS session \p tmgi, or when it is NULL of the URR
 * \p urr_id that the request \p xid (0: any) removed */
void smf_pdu_charging_take_volume(smf_sess_t *sess, const ogs_tmgi_t *tmgi, uint32_t urr_id, uint32_t xid, uint64_t octets);

/* The answer of the CHF to the request \p serial of the charging session \p id (NULL: none came) */
void smf_pdu_charging_answered(ogs_pool_id_t id, int serial, ogs_sbi_response_t *response);
/* The same, to the Create that was sent to a CHF discovered at the NRF */
void smf_pdu_charging_create_answered(smf_sess_t *sess, ogs_sbi_message_t *message);

/* Nchf_ConvergedCharging_Notify */
void smf_pdu_charging_handle_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

void smf_pdu_charging_final(void);

#ifdef __cplusplus
}
#endif

#endif /* SMF_PDU_CHARGING_H */
