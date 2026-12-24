/*
 * Copyright (C) 2019-2022 by Sukchan Lee <acetcom@gmail.com>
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

#ifndef UDR_SBI_PATH_H
#define UDR_SBI_PATH_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

int udr_sbi_open(void);
void udr_sbi_close(void);

/* The notification of a change of application data to the notificationUri of a subscription (TS 29.519 V19.9.0 clause 6.3.4): a POST
 * with an array of one ApplicationDataChangeNotif, which stays with the caller */
bool udr_sbi_send_application_data_notify(const char *notification_uri, OpenAPI_application_data_change_notif_t *notif);

#ifdef __cplusplus
}
#endif

#endif /* UDR_SBI_PATH_H */
