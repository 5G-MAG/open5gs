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

#ifndef SMF_MBS_SHARED_AMF_H
#define SMF_MBS_SHARED_AMF_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The failure of an AMF through which NG-RAN nodes set up the shared delivery of a multicast MBS session, TS 23.527 V19.5.0
 * clause 8.4.1.2: the requests to those nodes go through another AMF of the AMF set. */

/* The AMF instance \p nf_instance_id left the NRF: its NG-RAN nodes are of an alternative AMF from now on. They stay with it
 * when none is known. Returns the number of nodes that changed. */
int smf_mbs_shared_amf_lost(const char *nf_instance_id);

/* The AMF did not answer the N2MessageTransfer of \p xact, or answered that it is not available: the request, taken from
 * \p xact, is sent to an alternative AMF, once. Returns whether it was. */
bool smf_mbs_n2_transfer_unanswered(smf_mbs_sess_t *mbs_sess, ogs_sbi_xact_t *xact);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_SHARED_AMF_H */
