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

#ifndef SMF_MBS_N19MB_H
#define SMF_MBS_N19MB_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The hand-over point between the SMF, which has the UPFs of the PDU sessions, and the MB-SMF, which has the MB-UPF of the MBS
 * session: the N19mb DL tunnels (TS 23.247 V19.3.0 clause 7.2.1.3, steps 11b and 11c). An MB-SMF in this process takes them with a
 * call, another one with Nmbsmf_MBSSession_ContextUpdate.
 */

/* The N19mb DL tunnel of \p upf that the PDU sessions are given; NULL for none */
smf_mbs_n19mb_t *smf_mbs_n19mb_find(smf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *upf);

/* The MBS Session N4 Information that \p upf answered with: a tunnel starts, or one ends */
void smf_mbs_n19mb_take(smf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *upf, const ogs_pfcp_mbs_n4_information_t *info);

/* The tunnel of \p upf may not be there any more: the UPF refused it or restarted (\p mbs_sess NULL: those of every MBS session).
 * No PDU session is given it, and the MB-UPF goes on until the UPF says that it ends, or gives another. */
void smf_mbs_n19mb_forget(smf_mbs_sess_t *mbs_sess, ogs_pfcp_node_t *upf);

/* The MB-SMF refused a Nmbsmf_MBSSession_ContextUpdate.
 * [Implementation-defined] Jaime (UPV): it is not asked again until a PDU session of the UPF gets or changes its rules. */
void smf_mbs_n19mb_refused(smf_mbs_sess_t *mbs_sess);

/* The UPF answered the data of the tunnel with a GTP-U Error Indication, and the MB-SMF took the tunnel from the MB-UPF */
void smf_mbs_n19mb_lost(smf_mbs_sess_t *mbs_sess, const ogs_ip_t *addr, uint32_t teid);

void smf_mbs_n19mb_remove_all(smf_mbs_sess_t *mbs_sess);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_N19MB_H */
