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

#ifndef SMF_MBS_CONTEXT_UPDATE_H
#define SMF_MBS_CONTEXT_UPDATE_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Nmbsmf_MBSSession ContextUpdate between the SMF of the PDU sessions and the MB-SMF, for the individual delivery through a
 * UPF (TS 29.532 V19.3.0 clause 5.3.2.5 and TS 23.247 V19.3.0 clause 7.2.1.3 steps 11b to 11d) */

/* MB-SMF: the ContextUpdate of an SMF, that is, one with a requestedAction or a dlTunnelInfo */
bool smf_nmbsmf_handle_context_update_of_smf(ogs_sbi_stream_t *stream, ogs_sbi_message_t *message, smf_mbs_sess_t *mbs_sess);

/* SMF: asks the MB-SMF of \p mbs_sess, a copy of its context (mbs-subsc-copy.h), to start or to terminate the MBS data
 * reception with the N19mb DL tunnel of a UPF; \p addr is NULL for multicast transport, whose LL SSM and C-TEID are then in
 * the copy when the start is answered. Returns false when it cannot be asked. */
bool smf_mbs_context_update_send(smf_mbs_sess_t *mbs_sess, OpenAPI_context_update_action_e action, const ogs_ip_t *addr,
        uint32_t teid);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_CONTEXT_UPDATE_H */
