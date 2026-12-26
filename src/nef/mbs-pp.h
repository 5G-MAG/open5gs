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

#ifndef NEF_MBS_PP_H
#define NEF_MBS_PP_H

#include "northbound.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The MBS parameters of the AFs (TS 29.522 clause 4.4.29.4): the groups of
 * UEs that may join the multicast sessions, and the UEs that are kept
 * connected in them. The UDM has them (Nudm_ParameterProvision).
 */

void nef_handle_mbs_pp_create(nef_txn_t *txn);
void nef_handle_mbs_pp_list(nef_txn_t *txn);
void nef_handle_mbs_pp_replace(nef_txn_t *txn);
void nef_handle_mbs_pp_modify(nef_txn_t *txn);
void nef_handle_mbs_pp_delete(nef_txn_t *txn);

#ifdef __cplusplus
}
#endif

#endif /* NEF_MBS_PP_H */
