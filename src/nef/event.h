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

#ifndef NEF_EVENT_H
#define NEF_EVENT_H

#include "ogs-proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct nef_res_s nef_res_t;

typedef enum {
    NEF_EVT_BASE = OGS_MAX_NUM_OF_PROTO_EVENT,

    NEF_EVT_TMGI_EXPIRY,        /* the timer of the TMGIs of a NEF_RES_TMGI_ALLOC; h.sbi.data is the id of the resource */
    NEF_EVT_SUBSC_END,          /* the wait of a NEF_RES_MBS_SESSION_SUBSC whose session ended is over; h.sbi.data is the id of the resource */
    NEF_EVT_GM_ANN_WAIT,        /* the wait of the AF of a NEF_RES_GROUP_MSG for the announcement is over; h.sbi.data is the id of the resource */

    NEF_EVT_TOP,
} nef_event_e;

typedef struct nef_event_s {
    ogs_event_t h;
    nef_res_t *res;
} nef_event_t;

OGS_STATIC_ASSERT(OGS_EVENT_SIZE >= sizeof(nef_event_t));

nef_event_t *nef_event_new(int id);

const char *nef_event_get_name(nef_event_t *e);

#ifdef __cplusplus
}
#endif

#endif /* NEF_EVENT_H */
