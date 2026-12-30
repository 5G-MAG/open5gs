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
/* The PDU SESSION MODIFICATION COMMANDs that the UE is to answer (timer T3591 of TS 24.501) */
#ifndef SMF_GSM_COMMAND_H
#define SMF_GSM_COMMAND_H

#include "context.h"
#include "namf-build.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct smf_gsm_command_s {
    ogs_lnode_t lnode;          /* in the list gsm_command_list of the PDU session */
    ogs_pool_id_t sess_id;
    uint8_t pti;                /* unassigned when the network starts the procedure */
    bool with_n2;               /* the NG-RAN forwards it with N2 SM information that it may refuse */
    ogs_pkbuf_t *n1smbuf;
    ogs_timer_t *t3591;
    int expiries;
} smf_gsm_command_t;

/* Sends \p param to the AMF, and supervises the PDU SESSION MODIFICATION COMMAND in it, if any */
void smf_gsm_command_send(smf_sess_t *sess, ogs_sbi_stream_t *stream, smf_n1_n2_message_transfer_param_t *param);
/* The PDU SESSION MODIFICATION COMMAND \p n1smbuf is about to be sent */
void smf_gsm_command_supervise(smf_sess_t *sess, const ogs_pkbuf_t *n1smbuf, bool with_n2);
/* The UE answered the oldest one with \p pti */
void smf_gsm_command_answered(smf_sess_t *sess, uint8_t pti);
/* The UE sent a PDU SESSION MODIFICATION REQUEST; returns whether it is ignored */
bool smf_gsm_command_collides(smf_sess_t *sess);
/* The NG-RAN did not forward those that went with N2 SM information */
void smf_gsm_command_refused_by_ran(smf_sess_t *sess);
/* The AMF asks for the user plane again */
void smf_gsm_command_user_plane_activated(smf_sess_t *sess);
void smf_gsm_command_abort_all(smf_sess_t *sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_GSM_COMMAND_H */
