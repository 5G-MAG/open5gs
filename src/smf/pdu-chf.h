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

#ifndef SMF_PDU_CHF_H
#define SMF_PDU_CHF_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The SMF as consumer of Nchf_ConvergedCharging for the PDU session charging of 5G multicast services (TS 32.255 V19.7.0
 * clause 5.2.2.24): the charging session of a PDU session between the SMF and the CHF carries the multicast MBS sessions
 * that the PDU session has joined (the 5G Multicast Service of the PDU session information) and the time that it was joined
 * to each of them (a Used Unit Container with the MBS session and the MBS delivery method).
 *
 * This SMF has no Nchf charging of PDU sessions otherwise: the charging session of a PDU session is opened (Charging Data
 * Request [Initial]) when the PDU session joins its first multicast MBS session, kept while the PDU session exists, and
 * terminated (Charging Data Request [Termination]) when it is released. It is off unless smf.pduCharging.chf is
 * configured. */

typedef enum smf_pdu_chf_op_e {
    SMF_PDU_CHF_OP_NONE = 0,
    SMF_PDU_CHF_OP_CREATE,          /* Charging Data Request [Initial] */
    SMF_PDU_CHF_OP_UPDATE,          /* Charging Data Request [Update] */
    SMF_PDU_CHF_OP_RELEASE,         /* Charging Data Request [Termination] */
} smf_pdu_chf_op_e;

/* The state of an SBI transaction of this module carries this flag, so that the answer is told from one of the charging of
 * an MBS session */
#define SMF_PDU_CHF_XACT_FLAG 0x100

/* The MBS delivery method of a joined multicast MBS session (TS 32.291 V19.7.0 clause 6.1.6.3.14, MbsDeliveryMethod) */
typedef enum smf_pdu_chf_delivery_e {
    SMF_PDU_CHF_DELIVERY_SHARED = 0,
    SMF_PDU_CHF_DELIVERY_INDIVIDUAL,
} smf_pdu_chf_delivery_e;

/* The configuration smf.pduCharging.chf: \p selection is nrf (discovery at the NRF) or local (the apiRoot \p uri of the
 * CHF, an http or https URI that local requires), \p rating_group a positive number. Returns false, changing nothing,
 * when they are not acceptable. */
bool smf_pdu_chf_configure(const char *selection, const char *uri, const char *rating_group);

/* Whether the charging of the PDU sessions of multicast MBS sessions is configured */
bool smf_pdu_chf_enabled(void);

/* The PDU session \p sess has joined, or has left, the multicast MBS session \p mbs_sess (the SMF accepted the request of
 * the UE): TS 32.255 V19.7.0 clause 5.2.2.24, steps 11ch-a and 3ch-a (the Update with the trigger "Join Multicast MBS
 * session" and "Leave multicast MBS session") */
void smf_pdu_chf_joined(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);
void smf_pdu_chf_left(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);

/* The multicast MBS session \p mbs_sess reaches the PDU session \p sess by the delivery method \p method from now on: the
 * time of the previous method is closed (the Update with the trigger "MBS delivery method change") */
void smf_pdu_chf_delivery_changed(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, smf_pdu_chf_delivery_e method);

/* The UPF is asked to end the individual delivery of \p mbs_sess to the PDU session \p sess (the dissociation): its last usage comes with its
 * answer, so a leave that comes meanwhile is reported when smf_pdu_chf_usage_settled() says that the answer came. */
void smf_pdu_chf_usage_awaited(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);

/* The UPF reported \p downlink_octets of multicast data that reached the UE by the PDU session over the individual delivery of
 * \p mbs_sess (a usage report of the URR of that delivery): they are the volume of the container of the counts that are open */
void smf_pdu_chf_usage(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, uint64_t downlink_octets);

/* The UPF answered the dissociation (accepted or not), after the usage reports that came with the answer: a leave that waited for them
 * is reported now */
void smf_pdu_chf_usage_settled(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess);

/* The observer of the delivery method of the joins that the multicast branch has (smf_mbs_indiv_set_delivery_observer(): \p individual is
 * true for the 5GC Individual MBS traffic delivery method and false for the shared one): the same as smf_pdu_chf_delivery_changed(). The
 * multicast branch refers to it as a weak symbol, so that the two branches meet without a registration call. */
void smf_pdu_chf_delivery_observer(smf_sess_t *sess, smf_mbs_sess_t *mbs_sess, bool individual);

/* The PDU session is removed: the time of the sessions still joined is closed and the charging session terminated; the
 * state of the charging goes with it */
void smf_pdu_chf_sess_release(smf_sess_t *sess);

/* The request to the CHF (the data of the builder is the operation as a pointer-sized integer) */
ogs_sbi_request_t *smf_pdu_chf_build(smf_sess_t *sess, void *data);

/* The answer of the CHF to a request of this module (the SBI response event; \p state is that of the transaction) */
void smf_pdu_chf_handle_response(smf_sess_t *sess, int state, ogs_sbi_message_t *recvmsg);

/* The answer did not come in time (SMF_EVT_PDU_CHF_TIMEOUT) */
void smf_pdu_chf_timeout(ogs_pool_id_t sess_id, int serial);

/* Sends one request of the exchange: the selection of the CHF and the delivery are the sender's; replaceable for a test
 * that has no SBI. Returns false when the request could not be sent. */
typedef bool (*smf_pdu_chf_sender_f)(smf_sess_t *sess, smf_pdu_chf_op_e op,
        ogs_sbi_request_t *(*build)(smf_sess_t *sess, void *data), void *data);
void smf_pdu_chf_set_sender(smf_pdu_chf_sender_f sender);

/* The clock of the durations, replaceable for a test */
void smf_pdu_chf_set_clock(ogs_time_t (*clock)(void));

/* Introspection for tests and logs */
bool smf_pdu_chf_active(const smf_sess_t *sess);
smf_pdu_chf_op_e smf_pdu_chf_pending(const smf_sess_t *sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_PDU_CHF_H */
