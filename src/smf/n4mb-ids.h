/*
 * 5G-MAG Reference Tools
 * Copyright (C) 2024 iTEAM UPV <borieher@iteam.upv.es>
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

#ifndef SMF_N4MB_IDS_H
#define SMF_N4MB_IDS_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The MBS Session Identifier of an MBS session (TS 29.244 V19.6.0 clause 8.2.206) as a structure and as the octets of the IE; false, and
 * -1, when the NID of the session is not 11 hexadecimal digits */
bool smf_n4mb_fill_mbs_session_identifier(const smf_mbs_sess_t *mbs_sess, ogs_pfcp_mbs_session_identifier_t *id);
int smf_n4mb_encode_mbs_session_identifier(const smf_mbs_sess_t *mbs_sess, uint8_t *buf, int size);

/* The Multicast Transport Information of an MBS session (clause 8.2.207): its LL SSM and C-TEID, which the MB-UPF allocated */
void smf_n4mb_fill_multicast_transport_information(const smf_mbs_sess_t *mbs_sess, ogs_pfcp_multicast_transport_information_t *info);

#ifdef __cplusplus
}
#endif

#endif /* SMF_N4MB_IDS_H */
