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

#ifndef NEF_EVENT_H
#define NEF_EVENT_H

#include "ogs-proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NEF_EVENT_BASE = OGS_MAX_NUM_OF_PROTO_EVENT,

    NEF_EVENT_TIMER,

    MAX_NUM_OF_NEF_EVENT,
} nef_event_e;

typedef void (*nef_timer_f)(ogs_pool_id_t id);

typedef struct nef_event_s {
    ogs_event_t h;

    /* NEF_EVENT_TIMER */
    nef_timer_f expired;
    ogs_pool_id_t id;
} nef_event_t;

OGS_STATIC_ASSERT(OGS_EVENT_SIZE >= sizeof(nef_event_t));

nef_event_t *nef_event_new(int id);

/* Has expired(id) called by the state machine */
void nef_event_send_timer(nef_timer_f expired, ogs_pool_id_t id);

const char *nef_event_get_name(nef_event_t *e);

#ifdef __cplusplus
}
#endif

#endif /* NEF_EVENT_H */
