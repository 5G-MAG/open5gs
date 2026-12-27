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

#ifndef PCF_NMBSPOLICYAUTH_HANDLER_H
#define PCF_NMBSPOLICYAUTH_HANDLER_H

#include "mbs-policy.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The Npcf_MBSPolicyAuthorization service of TS 29.537 clause 6.2: POST /contexts, GET, PATCH and DELETE
 * /contexts/{contextId} */
bool pcf_nmbspolicyauth_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

#ifdef __cplusplus
}
#endif

#endif /* PCF_NMBSPOLICYAUTH_HANDLER_H */
