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

#ifndef NEF_NOTIFY_H
#define NEF_NOTIFY_H

#include "json.h"

#ifdef __cplusplus
extern "C" {
#endif

/* POST of body, that is taken, to a notification URI of the AF */
void nef_notify(const char *uri, cJSON *body);

/* The test event of TS 29.122 V19.8.0 clause 5.2.5.3 */
void nef_notify_test(const char *uri, const char *subscription);

#ifdef __cplusplus
}
#endif

#endif /* NEF_NOTIFY_H */
