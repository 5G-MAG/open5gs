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

#ifndef SMF_MBS_TMGI_H
#define SMF_MBS_TMGI_H

#include "context.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The expiry of the TMGIs: a timer at the nearest expiration time. When it passes, the MBS sessions of the expired
 * TMGIs are released and the TMGIs are given up. */

/* Starts the timer at the nearest expiration time, after a TMGI is allocated or refreshed */
void smf_tmgi_expiry_schedule(void);
bool smf_tmgi_expiry_scheduled(void);

/* Gives the timer back, when the SMF ends */
void smf_tmgi_expiry_final(void);

/* The timer has passed */
void smf_tmgi_expiry_expired(void);

#ifdef __cplusplus
}
#endif

#endif /* SMF_MBS_TMGI_H */
