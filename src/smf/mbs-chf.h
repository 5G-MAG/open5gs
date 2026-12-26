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

#ifndef SMF_MBS_CHF_H
#define SMF_MBS_CHF_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The MB-SMF as consumer of Nchf_ConvergedCharging for 5G MBS session charging (TS 32.279 V19.0.0): the MB-SMF
 * "initiates a charging session with Charging Data Request/Response [Initial], updates the charging session with
 * Charging Data Request/Response [Update], and terminates the charging session with Charging Data Request/Response
 * [Termination]" (clause 5.2.1.1), fed by the usage reports of the MB-UPF (src/smf/mbs-charging.c). It is off unless
 * smf.mbsCharging.chf is configured (the whole of MBS charging is optional, TS 29.244 clause 5.34.2.5).
 *
 * Scope: session charging without quota management (the MB-SMF "may support quota management for duration", clause
 * 5.1.2), with the chargeable events of table 5.2.1.2-1 that need neither a quota nor a limit: start, end, connection
 * established with and released from an NG-RAN and the UPF, change of the activity status, session context update.
 * [Not implemented] Jaime (UPV): Tariff Time Change, no tariff time is configured or received. */

typedef enum smf_mbs_chf_op_e {
    SMF_MBS_CHF_OP_NONE = 0,
    SMF_MBS_CHF_OP_CREATE,          /* Charging Data Request [Initial] */
    SMF_MBS_CHF_OP_UPDATE,          /* Charging Data Request [Update] */
    SMF_MBS_CHF_OP_RELEASE,         /* Charging Data Request [Termination] */
} smf_mbs_chf_op_e;

/* TS 32.291 V19.7.0 clause 6.1.6.3.11 (FailureHandling) */
typedef enum smf_mbs_chf_failure_handling_e {
    SMF_MBS_CHF_FAILURE_HANDLING_NONE = 0,
    SMF_MBS_CHF_FAILURE_HANDLING_TERMINATE,
    SMF_MBS_CHF_FAILURE_HANDLING_CONTINUE,
    SMF_MBS_CHF_FAILURE_HANDLING_RETRY_AND_TERMINATE,
} smf_mbs_chf_failure_handling_e;

/* How the CHF is selected (TS 32.279 clause 5.1.5), in the order of the operator's policy */
typedef enum smf_mbs_chf_selection_e {
    SMF_MBS_CHF_SELECTION_NRF = 1,      /* NRF based discovery */
    SMF_MBS_CHF_SELECTION_LOCAL,        /* locally provisioned: smf.mbsCharging.chf.uri */
} smf_mbs_chf_selection_e;

/* The chargeable events of the MB-SMF that have a Trigger Type of TS 32.291 clause 6.1.6.3.6 (the MB-SMF triggers) */
typedef enum smf_mbs_chf_trigger_e {
    SMF_MBS_CHF_TRIGGER_NGRAN_ESTABLISHED = 0,
    SMF_MBS_CHF_TRIGGER_NGRAN_RELEASED,
    SMF_MBS_CHF_TRIGGER_UPF_ESTABLISHED,
    SMF_MBS_CHF_TRIGGER_UPF_RELEASED,
    SMF_MBS_CHF_TRIGGER_ACTIVITY_ACTIVE,
    SMF_MBS_CHF_TRIGGER_ACTIVITY_INACTIVE,
    SMF_MBS_CHF_TRIGGER_CONTEXT_UPDATE,
    SMF_MBS_CHF_TRIGGER_NUM,
} smf_mbs_chf_trigger_e;

/* The configuration smf.mbsCharging.chf: \p selection is the text of its key (a comma separated list of nrf and local
 * in the order of priority), \p uri the apiRoot of the CHF (required with local), \p rating_group a positive number,
 * \p failure_handling TERMINATE, CONTINUE or RETRY_AND_TERMINATE. All of them are required: no clause names a value
 * (rule 12) and TS 32.279 does not say where the rating group comes from. Returns false, changing nothing, when they
 * are not acceptable. */
bool smf_mbs_chf_configure(const char *selection, const char *uri, const char *rating_group,
        const char *failure_handling);

/* The NF instance ID of the MB-UPF (smf.mbsCharging.mbUpfId), which the charging data names when it is known: no clause
 * says how the MB-SMF learns it, and a PFCP peer has none. NULL forgets it. Returns false, changing nothing, when \p id is no
 * NfInstanceId (a UUID). */
bool smf_mbs_chf_set_mb_upf_id(const char *id);

/* The NF instance IDs of the UPFs that receive a multicast MBS session by 5GC individual MBS traffic delivery (smf.mbsCharging.upfIds),
 * by the PFCP address of the UPF: the charging data lists the UPFs that have established tunnels with the MB-UPF by them (the
 * uPFIDs of its service area, TS 32.279 clause 5.1.3), and no clause says how the MB-SMF learns the ID, which a PFCP peer has
 * none of. An address that is not one, and an ID that is no NfInstanceId (a UUID), are refused (false, nothing added);
 * smf_mbs_chf_clear_upf_ids() forgets the list. */
bool smf_mbs_chf_add_upf_id(const char *address, const char *id);
void smf_mbs_chf_clear_upf_ids(void);

/* Whether the MB-SMF is to do converged charging; the rating group of the used units */
bool smf_mbs_chf_enabled(uint32_t *rating_group);

/* The request to the CHF (the data of the builder is the exchange's operation as a pointer-sized integer) */
ogs_sbi_request_t *smf_nchf_convergedcharging_build(smf_mbs_sess_t *mbs_sess, void *data);

/* Sends one request of the exchange: the selection of the CHF and the delivery are the sender's; replaceable for a test
 * that has no SBI. Returns false when the request could not be sent. */
typedef bool (*smf_mbs_chf_sender_f)(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_op_e op,
        ogs_sbi_request_t *(*build)(smf_mbs_sess_t *mbs_sess, void *data), void *data);
void smf_mbs_chf_set_sender(smf_mbs_chf_sender_f sender);

/* What the Create of the MBS session does once the CHF has answered (the N4mb Session Establishment); replaceable for a
 * test that has no PFCP peer. */
typedef void (*smf_mbs_chf_continue_f)(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream);
void smf_mbs_chf_set_continue(smf_mbs_chf_continue_f fn);

/* What the MB-SMF does with the answer of the CHF to a Create (TS 32.291 V19.7.0 clause 6.1.7.3, table 6.1.7.3-1) */
typedef enum smf_mbs_chf_outcome_e {
    SMF_MBS_CHF_OUTCOME_OK = 0,         /* the CHF accepted: charging goes on */
    SMF_MBS_CHF_OUTCOME_NOT_APPLICABLE, /* CHARGING_NOT_APPLICABLE: the service goes on without charging */
    SMF_MBS_CHF_OUTCOME_DENIED,         /* the CHF does not authorize the start */
    SMF_MBS_CHF_OUTCOME_FAILED,         /* no answer of the CHF that can be used: the failure handling decides */
} smf_mbs_chf_outcome_e;

smf_mbs_chf_outcome_e smf_mbs_chf_classify(smf_mbs_chf_op_e op, int status, const char *cause);

/* Starts Charging Data Request [Initial] for the session (TS 32.279 clause 5.2.2.2.2, step 13ch-a), whose Create request
 * waits on \p stream. Returns true when the exchange is under way (the answer arrives in
 * smf_mbs_chf_handle_response(), and the Create goes on with smf_nmbsmf_mbs_session_charged_continue()); false when
 * the consumer has been answered or the Create goes on without charging: \p *go_on tells which. */
bool smf_mbs_chf_create_send(smf_mbs_sess_t *mbs_sess, ogs_sbi_stream_t *stream, bool *go_on);

/* The answer of the CHF to the request in flight of the session (the SBI response event) */
void smf_mbs_chf_handle_response(smf_mbs_sess_t *mbs_sess, int xact_state, ogs_sbi_message_t *recvmsg);

/* The answer did not come in time (SMF_EVT_MBS_CHF_TIMEOUT) */
void smf_mbs_chf_timeout(ogs_pool_id_t mbs_sess_id, int serial);

/* The Nchf_ConvergedCharging_Notify of the CHF (POST to the notification URI of the Initial): re-authorization makes the MB-SMF
 * report the usage with an Update, abort makes it terminate the charging session of the MBS session, which goes on */
void smf_mbs_chf_handle_notify(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message);

/* Usage of the MB-UPF: the volume of downlink data (octets) of a usage report is counted into the current counts */
void smf_mbs_chf_take_volume(smf_mbs_sess_t *mbs_sess, uint64_t downlink_volume);
/* The times of the first and of the last packet of that usage */
void smf_mbs_chf_take_packet_times(smf_mbs_sess_t *mbs_sess, ogs_time_t first, ogs_time_t last);

/* A chargeable event: the connection of the NG-RAN node \p ran_id (its GlobalRanNodeId as JSON text) with the MB-UPF
 * is established (\p established) or released. With a Query URR sent (\p query_follows) the counts are closed when its
 * usage report is in (smf_mbs_chf_reports_taken()), else at once. */
void smf_mbs_chf_connection_event(smf_mbs_sess_t *mbs_sess, bool established, const char *ran_id, bool query_follows);

/* The activity status of the multicast MBS session changed (to the one in \p mbs_sess->activity_status): the counts close
 * and the Update goes with the trigger, when the CHF has it enabled (TS 32.279 V19.0.0 table 5.2.1.2-1) */
void smf_mbs_chf_activity_changed(smf_mbs_sess_t *mbs_sess);

/* A chargeable event of the session itself: the connection with the UPF, the activity status, the update of its context.
 * To be called before the MB-UPF is told of the change: with a URR there the usage is queried first. */
void smf_mbs_chf_session_event(smf_mbs_sess_t *mbs_sess, smf_mbs_chf_trigger_e trigger);

/* The usage reports of a Session Modification Response are in: the counts of the events that waited for them close */
void smf_mbs_chf_reports_taken(smf_mbs_sess_t *mbs_sess);

/* Starts Charging Data Request [Termination] for the end of the session (TS 32.279 clause 5.2.2.2.3, step 7ch-a), once
 * the final usage of the MB-UPF is in. Returns true when the session is kept until the exchange is over (the release of
 * the session goes on in the handler of its answer); false when there is nothing to terminate. */
bool smf_mbs_chf_release_send(smf_mbs_sess_t *mbs_sess);

/* The session is dropped before its normal release (the establishment failed, the MB-UPF lost the session, a request to the
 * MB-UPF was not answered): its charging session is terminated first, and the session released when the CHF has answered; with
 * no charging session it is released at once. */
void smf_mbs_chf_release_session(smf_mbs_sess_t *mbs_sess);

/* The state of the charging goes with the session */
void smf_mbs_chf_sess_clear(smf_mbs_sess_t *mbs_sess);

/* Introspection for tests and logs */
smf_mbs_chf_op_e smf_mbs_chf_pending(const smf_mbs_sess_t *mbs_sess);
bool smf_mbs_chf_active(const smf_mbs_sess_t *mbs_sess);
int smf_mbs_chf_containers_waiting(const smf_mbs_sess_t *mbs_sess);
bool smf_mbs_chf_trigger_enabled(const smf_mbs_sess_t *mbs_sess, smf_mbs_chf_trigger_e trigger,
        OpenAPI_trigger_category_e *category);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_CHF_H */
