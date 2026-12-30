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
#include "gsm-command.h"

/* TS 24.501 V19.8.0 table 10.3.2 */
#define T3591_DURATION ogs_time_from_sec(16)
#define T3591_DURATION_SATELLITE ogs_time_from_sec(22)
/* TS 24.501 V19.8.0 clause 6.3.2.5: “This retransmission is repeated four times, i.e. on the fifth expiry of timer T3591, the SMF shall abort the procedure and enter the state PDU SESSION ACTIVE.” */
#define T3591_MAX_RETRANSMISSIONS 4

static void t3591_expired(void *data);
static void end_answers_to_requests(smf_sess_t *sess);

static ogs_time_t t3591_duration(const smf_sess_t *sess)
{
    switch (sess->sbi_rat_type) {
    case OpenAPI_rat_type_NR_LEO:
    case OpenAPI_rat_type_NR_MEO:
    case OpenAPI_rat_type_NR_GEO:
    case OpenAPI_rat_type_NR_OTHER_SAT:
        return T3591_DURATION_SATELLITE;
    default:
        return T3591_DURATION;
    }
}

static void command_free(smf_sess_t *sess, smf_gsm_command_t *command)
{
    ogs_list_remove(&sess->gsm_command_list, command);
    ogs_timer_delete(command->t3591);
    ogs_pkbuf_free(command->n1smbuf);
    ogs_free(command);
}

void smf_gsm_command_send(smf_sess_t *sess, ogs_sbi_stream_t *stream, smf_n1_n2_message_transfer_param_t *param)
{
    ogs_assert(sess);
    ogs_assert(param);

    if (param->n1smbuf)
        smf_gsm_command_supervise(sess, param->n1smbuf, param->n2smbuf != NULL);
    smf_namf_comm_send_n1_n2_message_transfer(sess, stream, param);
}

/* [Implementation-defined] Jaime (UPV): the commands that follow each other without waiting for the answer to the first are
 * supervised one by one. The UE answers in their order, all with the same PTI. */
void smf_gsm_command_supervise(smf_sess_t *sess, const ogs_pkbuf_t *n1smbuf, bool with_n2)
{
    smf_gsm_command_t *command = NULL;
    uint8_t pti;

    ogs_assert(sess);
    ogs_assert(n1smbuf && n1smbuf->len >= sizeof(ogs_nas_5gsm_header_t));

    pti = ((const ogs_nas_5gsm_header_t *)n1smbuf->data)->procedure_transaction_identity;
    if (pti != OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED)
        end_answers_to_requests(sess);
    command = ogs_calloc(1, sizeof(*command));
    ogs_assert(command);
    command->sess_id = sess->id;
    command->pti = pti;
    command->with_n2 = with_n2;
    command->n1smbuf = ogs_pkbuf_copy((ogs_pkbuf_t *)n1smbuf);
    ogs_assert(command->n1smbuf);
    command->t3591 = ogs_timer_add(ogs_app()->timer_mgr, t3591_expired, command);
    ogs_assert(command->t3591);
    ogs_timer_start(command->t3591, t3591_duration(sess));
    ogs_list_add(&sess->gsm_command_list, command);
}

static void t3591_expired(void *data)
{
    smf_gsm_command_t *command = data;
    smf_sess_t *sess = NULL;
    smf_n1_n2_message_transfer_param_t param;

    ogs_assert(command);
    sess = smf_sess_find_by_id(command->sess_id);
    ogs_assert(sess);

    /* the PDU session is being released, or is of the EPS now */
    if (sess->epc || !OGS_FSM_CHECK(&sess->sm, smf_gsm_state_operational)) {
        command_free(sess, command);
        return;
    }
    /* [Implementation-defined] Jaime (UPV): what the NG-RAN and the UPF have of the modification stays, and the PDU session is
     * not released */
    if (++command->expiries > T3591_MAX_RETRANSMISSIONS) {
        ogs_error("[%d] The UE does not answer the PDU SESSION MODIFICATION COMMAND", sess->psi);
        command_free(sess, command);
        return;
    }

    ogs_warn("[%d] T3591 expired: PDU SESSION MODIFICATION COMMAND sent again [%d]", sess->psi, command->expiries);
    memset(&param, 0, sizeof(param));
    param.state = SMF_NETWORK_REQUESTED_PDU_SESSION_MODIFICATION;
    param.n1smbuf = ogs_pkbuf_copy(command->n1smbuf);
    ogs_assert(param.n1smbuf);
    command->with_n2 = false;
    ogs_timer_start(command->t3591, t3591_duration(sess));
    smf_namf_comm_send_n1_n2_message_transfer(sess, NULL, &param);
}

void smf_gsm_command_answered(smf_sess_t *sess, uint8_t pti)
{
    smf_gsm_command_t *command = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->gsm_command_list, command)
        if (command->pti == pti) {
            command_free(sess, command);
            return;
        }
}

/* TS 24.501 V19.8.0 clause 6.3.2.5: “ignore the PDU SESSION MODIFICATION REQUEST message received in the state PDU SESSION MODIFICATION PENDING and proceed with the network-requested PDU session modification procedure as if no PDU SESSION MODIFICATION REQUEST message was received from the UE.”
 * [Implementation-defined] Jaime (UPV): not when the command answers a request of the UE: the UE repeats that request because it
 * lacks the command, or has ended with it. The new request replaces it. */
bool smf_gsm_command_collides(smf_sess_t *sess)
{
    smf_gsm_command_t *command = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->gsm_command_list, command)
        if (command->pti == OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED)
            return true;
    end_answers_to_requests(sess);
    return false;
}

static void end_answers_to_requests(smf_sess_t *sess)
{
    smf_gsm_command_t *command = NULL, *next = NULL;

    ogs_list_for_each_safe(&sess->gsm_command_list, next, command)
        if (command->pti != OGS_NAS_PROCEDURE_TRANSACTION_IDENTITY_UNASSIGNED)
            command_free(sess, command);
}

/* TS 24.501 V19.8.0 clause 6.3.2.5: “If the SMF determines based on content of the n2SmInfo attribute specified in 3GPP TS 29.502 [20A] that the DL NAS TRANSPORT message carrying the PDU SESSION MODIFICATION COMMAND message was not forwarded to the UE by the 5G access network, then the SMF shall abort the procedure and enter the state PDU SESSION ACTIVE.” */
void smf_gsm_command_refused_by_ran(smf_sess_t *sess)
{
    smf_gsm_command_t *command = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->gsm_command_list, next, command)
        if (command->with_n2)
            command_free(sess, command);
}

/* TS 24.501 V19.8.0 clause 6.3.2.5: “After the completion of re-establishment of the user-plane resources for the PDU session, the SMF can re-initiate the network-requested PDU session modification procedure for the PDU session.”
 * [Implementation-defined] Jaime (UPV): it does when T3591, started again, expires, if the UE did not answer until then. */
void smf_gsm_command_user_plane_activated(smf_sess_t *sess)
{
    smf_gsm_command_t *command = NULL;

    ogs_assert(sess);

    ogs_list_for_each(&sess->gsm_command_list, command) {
        command->expiries = 0;
        ogs_timer_start(command->t3591, t3591_duration(sess));
    }
}

void smf_gsm_command_abort_all(smf_sess_t *sess)
{
    smf_gsm_command_t *command = NULL, *next = NULL;

    ogs_assert(sess);

    ogs_list_for_each_safe(&sess->gsm_command_list, next, command)
        command_free(sess, command);
}
