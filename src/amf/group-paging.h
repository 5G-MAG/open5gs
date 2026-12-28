/*
 * Copyright (C) 2019-2025 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef AMF_GROUP_PAGING_H
#define AMF_GROUP_PAGING_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Pages the UEs of the group that are still in CM-IDLE, TS 23.247 V19.3.0 clause 7.2.5.2 step 5. False when nobody was
 * paged and somebody was to be. */
bool amf_group_paging_send(const amf_mbs_group_paging_t *paging);

/* Takes the paging strategy of the operator for the ARP priority level and the 5QI of the session; -1: not known */
void amf_group_paging_set_strategy(amf_mbs_group_paging_t *paging, int arp, int five_qi);

#ifdef __cplusplus
}
#endif

#endif /* AMF_GROUP_PAGING_H */
