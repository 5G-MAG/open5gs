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

#ifndef NEF_GROUP_MSG_H
#define NEF_GROUP_MSG_H

#include "northbound.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * MBS group message delivery: the NEF gives the message to the MBSF as a file,
 * as an MBS Application Provider does (TS 29.522 clause 5.29).
 */

#define NEF_CALLBACK_GROUP_MSG_STATUS "mbs-group-msg-status"

void nef_handle_group_msg_status(nef_txn_t *txn);

#ifdef __cplusplus
}
#endif

#endif /* NEF_GROUP_MSG_H */
