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

#ifndef BSF_NBSF_MBS_HANDLER_H
#define BSF_NBSF_MBS_HANDLER_H

#include "mbs-binding.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The pcf-mbs-bindings resource of the Nbsf_Management service (TS 29.521 clauses 5.3.9 and 5.3.10): POST and GET
 * /pcf-mbs-bindings, PATCH and DELETE /pcf-mbs-bindings/{bindingId} */
bool bsf_nbsf_mbs_binding_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg);

#ifdef __cplusplus
}
#endif

#endif /* BSF_NBSF_MBS_HANDLER_H */
