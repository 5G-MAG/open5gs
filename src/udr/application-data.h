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

#ifndef UDR_APPLICATION_DATA_H
#define UDR_APPLICATION_DATA_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The application data of the Nudr_DataRepository service (TS 29.519 V19.9.0 clause 6): the IPTV configurations and the subscriptions to the
 * changes. The request is answered, and the subscribers are notified.
 *
 * [Not implemented] Jaime (UPV): the other application data (PFDs, traffic influence, BDT policies...), because no NF here uses them. A
 * subscription to them is accepted, and there is nothing to notify.
 */
void udr_application_data_handle(ogs_sbi_stream_t *stream, ogs_sbi_message_t *recvmsg, ogs_sbi_request_t *request);

#ifdef __cplusplus
}
#endif

#endif /* UDR_APPLICATION_DATA_H */
